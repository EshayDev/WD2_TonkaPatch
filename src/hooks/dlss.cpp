#include "hooks/dlss.hpp"
#include "hooks/dlss_camera.hpp"
#include "hooks/dlss_shaders.hpp"
#include "hooks/proxy_present.hpp"
#include "logger.hpp"
#include "win32/image.hpp"
#include <safetyhook/mid_hook.hpp>

#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <utility>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <string_view>
#include <wrl/client.h>

namespace hooks::dlss {
namespace {
    using Microsoft::WRL::ComPtr;
    using Device = ID3D11Device;
    using Context = ID3D11DeviceContext;
    using List = ID3D11CommandList;
    using Buffer = ID3D11Buffer;
    using SRV = ID3D11ShaderResourceView;
    using RTV = ID3D11RenderTargetView;
    using Texture = ID3D11Texture2D;
    using Pixel = ID3D11PixelShader;

    struct Surface {
        ComPtr<Texture> texture;
        ComPtr<SRV> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;

        bool create(Device *d, UINT w, UINT h, DXGI_FORMAT format) {
            D3D11_TEXTURE2D_DESC desc {};
            desc.Width = w;
            desc.Height = h;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = format;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            return SUCCEEDED(d->CreateTexture2D(&desc, nullptr, &texture)) &&
                   SUCCEEDED(d->CreateShaderResourceView(texture.Get(), nullptr, &srv)) &&
                   SUCCEEDED(d->CreateUnorderedAccessView(texture.Get(), nullptr, &uav));
        }
    };

    ComPtr<ID3DBlob> compile(const char *source, const char *entry, const char *target) {
        ComPtr<ID3DBlob> result, errors;
        if (FAILED(D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry,
                              target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &result, &errors))) {
            log::get()->error("Scene shader {}: {}", entry, errors ? (char *)errors->GetBufferPointer() : "compile failed");
        }
        return result;
    }

    struct Renderer {
        Device *device {};
        UINT w {}, h {}, ow {}, oh {};
        Surface color, motion, depth, output;
        ComPtr<ID3D11ComputeShader> prepare;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<Pixel> pixel;
        ComPtr<Buffer> temporal;
        bool valid {};

        bool init(Device *d) {
            auto cs = compile(prepare_source, "prepare", "cs_5_0");
            auto vs = compile(output_source, "vertex", "vs_5_0");
            auto ps = compile(output_source, "pixel", "ps_5_0");
            D3D11_BUFFER_DESC desc {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
            return cs && vs && ps &&
                SUCCEEDED(d->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &prepare)) &&
                SUCCEEDED(d->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) &&
                SUCCEEDED(d->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel)) &&
                SUCCEEDED(d->CreateBuffer(&desc, nullptr, &temporal)) &&
                color.create(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT) &&
                motion.create(d, w, h, DXGI_FORMAT_R16G16_FLOAT) &&
                depth.create(d, w, h, DXGI_FORMAT_R32_FLOAT) &&
                output.create(d, ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
    };

    // Recording workers finish out of order. Carry references on their own
    // command lists, then consume in GPU submission order, never worker order.
    constexpr GUID pass_key {0x1bfbbe87,0x2345,0x4ae3,{0xa2,0xdc,0x61,0x7c,0xa3,0x21,0x15,0x52}};
    constexpr GUID shader_key {0x25a2f16a,0xd25c,0x4e7b,{0xbe,0x61,0x2f,0x2d,0xb6,0xd7,0xed,0xfa}};
    struct Pass final : IUnknown {
        std::atomic<ULONG> refs {1};
        ComPtr<SRV> depth, velocity, scene;
        ComPtr<ID3D11Resource> geometry_depth, geometry_motion, effect_depth;
        const char *effect = "none";
        const char *source = "unknown";
        ComPtr<RTV> target;
        ComPtr<Buffer> viewport, gamma;
        ComPtr<List> prefix, tail;
        dlss_camera::View view;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (id != __uuidof(IUnknown)) return E_NOINTERFACE;
            *out = this;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override {
            auto count = --refs;
            if (!count) delete this;
            return count;
        }
    };

    ComPtr<Pass> get_pass(ID3D11DeviceChild *object) {
        ComPtr<Pass> pass;
        UINT size = sizeof(Pass *);
        object->GetPrivateData(pass_key, &size, pass.GetAddressOf());
        return pass;
    }

    bool describe(ID3D11View *view, D3D11_TEXTURE2D_DESC &desc) {
        if (!view) return false;
        ComPtr<ID3D11Resource> resource;
        ComPtr<Texture> texture;
        view->GetResource(&resource);
        if (FAILED(resource.As(&texture))) return false;
        texture->GetDesc(&desc);
        return desc.SampleDesc.Count == 1 && desc.ArraySize == 1;
    }

    // A deferred context can discard and rename its dynamic constants after
    // recording. Copy inside the originating list while the binding is valid.
    ComPtr<Buffer> constants(Context *c, UINT slot, UINT minimum) {
        constexpr GUID viewport_key {0x65688b63,0xb268,0x43f4,{0x94,0x11,0x88,0xaa,0x60,0x39,0x77,0x3a}};
        constexpr GUID gamma_key {0x0c3a8947,0xe557,0x4764,{0x96,0xba,0x2c,0x22,0x56,0xd7,0x72,0x11}};
        const GUID &key = minimum == 64 ? gamma_key : viewport_key;
        ComPtr<Buffer> source, copy;
        c->PSGetConstantBuffers(slot, 1, &source);
        if (!source) return {};
        D3D11_BUFFER_DESC desc;
        source->GetDesc(&desc);
        if (desc.ByteWidth < minimum || desc.ByteWidth > 65536) return {};
        UINT size = sizeof(Buffer *);
        if (SUCCEEDED(c->GetPrivateData(key, &size, copy.GetAddressOf())) && copy) {
            D3D11_BUFFER_DESC current;
            copy->GetDesc(&current);
            if (current.ByteWidth == desc.ByteWidth) {
                c->CopyResource(copy.Get(), source.Get());
                return copy;
            }
            copy.Reset();
        }
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        ComPtr<Device> device;
        c->GetDevice(&device);
        if (SUCCEEDED(device->CreateBuffer(&desc, nullptr, &copy))) {
            c->SetPrivateDataInterface(key, copy.Get());
            c->CopyResource(copy.Get(), source.Get());
        }
        return copy;
    }

    enum class Stage { gamma, blur, reflections, reflections_alt, tonemap };
    // Most lists end with gamma. Phone transitions can batch UI into that
    // same list. Split only if a subsequent draw actually arrives.
    thread_local Context *last_gamma {};
    void capture(Context *c) {
        ComPtr<Pixel> shader;
        c->PSGetShader(&shader, nullptr, nullptr);
        Stage stage {};
        UINT size = sizeof(stage);
        if (!shader || FAILED(shader->GetPrivateData(shader_key, &size, &stage))) return;
        auto pass = get_pass(c);
        if (!pass) {
            pass.Attach(new (std::nothrow) Pass);
            if (!pass || FAILED(c->SetPrivateDataInterface(pass_key, pass.Get()))) return;
        }
        if (pass->prefix) return; // Never replace scene inputs with bindings from the UI tail.
        if (stage == Stage::gamma) {
            last_gamma = c;
            c->PSGetShaderResources(0, 1, &pass->scene);
            c->OMGetRenderTargets(1, &pass->target, nullptr);
            pass->gamma = constants(c, 0, 64);
        } else {
            const bool blur = stage == Stage::blur, alt = stage == Stage::reflections_alt;
            ComPtr<SRV> depth, velocity;
            c->PSGetShaderResources(blur ? 0 : alt ? 1 : 2, 1, &depth);
            D3D11_TEXTURE2D_DESC z {};
            if (!describe(depth.Get(), z) || z.Format != DXGI_FORMAT_R32G8X24_TYPELESS) return;
            if (stage != Stage::tonemap) {
                c->PSGetShaderResources(blur ? 2 : alt ? 5 : 7, 1, &velocity);
                D3D11_TEXTURE2D_DESC v {};
                if (!describe(velocity.Get(), v) || v.Format != DXGI_FORMAT_R16G16_FLOAT ||
                    v.Width != z.Width || v.Height != z.Height) return;
                pass->velocity = velocity;
                depth->GetResource(&pass->effect_depth);
                pass->effect = blur ? "blur" : alt ? "SSR t5" : "SSR t7";
            }
            pass->depth = depth;
            pass->source = stage == Stage::tonemap ? "tone map" : pass->effect;
            pass->viewport = constants(c, blur || alt ? 0 : 1, 3008);
            // Match the camera to the recorded depth/velocity pass. The next
            // camera can already be built when this list reaches the GPU.
            if (proxy_present::wants_inputs() || method == Method::fsr) pass->view = dlss_camera::snapshot();
        }
    }

    // Immediate-thread only. No references to swap-chain buffers survive the list.
    struct History {
        std::array<float, 16> previous {};
        bool has_previous {};
        Renderer gpu;
        ComPtr<Pass> inputs;
        ComPtr<ID3D11Resource> geometry_depth, geometry_motion, effect_depth;
        ComPtr<SRV> effect_motion;
        const char *effect = "none";
        unsigned missed {};
        bool waiting {};
        bool disabled {};
        ULONGLONG last {};
        bool reset = true;
    };

    void resolve(Context *context, Pass &scene, History &history) {
        auto inputs = std::move(history.inputs);
        auto geometry_depth = std::move(history.geometry_depth);
        auto geometry_motion = std::move(history.geometry_motion);
        auto effect_depth = std::move(history.effect_depth);
        auto velocity_view = std::move(history.effect_motion);
        auto &gpu = history.gpu;
        const bool reset = std::exchange(history.reset, true);
        const bool fg = proxy_present::wants_inputs();
        const bool sr = method != Method::off;
        if ((!sr && !fg) || history.disabled || !scene.gamma) return;
        const bool snapshot = fg || method == Method::fsr;
        auto jitter = snapshot && inputs ? inputs->view.jitter : dlss_camera::current();
        if (jitter.x == 0 && jitter.y == 0) return;
        if (reset || !sr) jitter = {};
        D3D11_TEXTURE2D_DESC src, dst, depth;
        if (!describe(scene.scene.Get(), src) || !describe(scene.target.Get(), dst)) return;
        if (!inputs || !inputs->viewport || !describe(inputs->depth.Get(), depth) ||
            src.Width != depth.Width || src.Height != depth.Height) {
            if (++history.missed == 120) {
                log::get()->warn("No matching scene depth/viewport in 120 gamma passes. Using native resolution until inputs return.");
                history.waiting = true;
                dlss_camera::set_native(true);
            }
            return;
        }
        history.missed = 0;
        if (std::exchange(history.waiting, false)) dlss_camera::set_native(false);
        if (std::abs(float(src.Width) - float(dst.Width) * ratio()) > 3 ||
            std::abs(float(src.Height) - float(dst.Height) * ratio()) > 3) return;
        ComPtr<Device> d;
        context->GetDevice(&d);
        ComPtr<ID3D11Resource> z;
        inputs->depth->GetResource(&z);
        if (effect_depth != z) velocity_view.Reset();
        const char *motion_source = velocity_view ? history.effect : "camera only";
        if (geometry_motion && geometry_depth == z) {
            ComPtr<SRV> motion;
            if (SUCCEEDED(d->CreateShaderResourceView(geometry_motion.Get(), nullptr, &motion))) {
                velocity_view = motion;
                motion_source = "G-buffer RTV4";
            }
        }
        auto *c = context;
        const bool changed = gpu.device != d.Get() || gpu.w != src.Width || gpu.h != src.Height ||
                             gpu.ow != dst.Width || gpu.oh != dst.Height;
        if (changed) {
            gpu = {};
            gpu.device = d.Get();
            gpu.w = src.Width;
            gpu.h = src.Height;
            gpu.ow = dst.Width;
            gpu.oh = dst.Height;
            gpu.valid = gpu.init(d.Get());
            log::get()->info("Scene resources {}x{} -> {}x{}: {}", gpu.w, gpu.h, gpu.ow, gpu.oh, gpu.valid);
        }
        if (!gpu.valid) {
            history.disabled = true;
            dlss_camera::set_native(true);
            return;
        }
        const auto now = GetTickCount64();
        const bool restart = reset || changed || now - history.last > 250 ||
                             (snapshot ? inputs->view.cut : dlss_camera::camera_cut());
        const float params[] {float(gpu.w), float(gpu.h), 0, 0};
        c->UpdateSubresource(gpu.temporal.Get(), 0, nullptr, params, 0, 0);
        Buffer *cb[] {inputs->viewport.Get(), gpu.temporal.Get()};
        // A null t2 reads zero: use camera reprojection when WD2 omits object vectors.
        SRV *srvs[] {scene.scene.Get(), inputs->depth.Get(), velocity_view.Get()};
        ID3D11UnorderedAccessView *uavs[] {gpu.color.uav.Get(), gpu.depth.uav.Get(), gpu.motion.uav.Get()};
        c->CSSetConstantBuffers(0, 2, cb);
        c->CSSetShaderResources(0, 3, srvs);
        c->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
        c->CSSetShader(gpu.prepare.Get(), nullptr, 0);
        c->Dispatch((gpu.w + 7) / 8, (gpu.h + 7) / 8, 1);
        c->ClearState();
        Frame frame {gpu.color.texture.Get(), gpu.depth.texture.Get(), gpu.motion.texture.Get(),
                     gpu.output.texture.Get(), mode};
        frame.reset = restart;
        frame.jitter_x = jitter.x;
        frame.jitter_y = jitter.y;
        frame.hdr = false;
        frame.inverted_depth = true;
        frame.view_proj = inputs->view.matrix.data();
        if (!sr || evaluate(context, frame, true)) {
            if (sr) {
                D3D11_VIEWPORT viewport {0, 0, float(gpu.ow), float(gpu.oh), 0, 1};
                c->RSSetViewports(1, &viewport);
                c->OMSetRenderTargets(1, scene.target.GetAddressOf(), nullptr);
                c->VSSetShader(gpu.vertex.Get(), nullptr, 0);
                c->PSSetShader(gpu.pixel.Get(), nullptr, 0);
                c->PSSetConstantBuffers(0, 1, scene.gamma.GetAddressOf());
                c->PSSetShaderResources(0, 1, gpu.output.srv.GetAddressOf());
                c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                c->Draw(3, 0);
            }
            if (fg) {
                c->OMSetRenderTargets(0, nullptr, nullptr);
                streamline_fg::Camera camera {};
                camera.jitter_x = jitter.x;
                camera.jitter_y = jitter.y;
                camera.depth_inverted = true;
                camera.reset = restart || !history.has_previous;
                camera.view_proj = inputs->view.matrix;
                history.has_previous = streamline_fg::reproject(camera, history.previous);
                if (history.has_previous) {
                    history.previous = camera.view_proj;
                    proxy_present::submit_inputs(c, gpu.depth.texture.Get(), gpu.motion.texture.Get(),
                                                 gpu.w, gpu.h, scene.target.Get(), camera);
                }
            }
            if (!history.last)
                log::get()->info("Scene inputs: depth {}, motion {}", inputs->source, motion_source);
            history.last = now;
            history.reset = false;
        } else {
            log::get()->warn("{} evaluation failed. Restoring native resolution.", name());
            history.disabled = true;
            dlss_camera::set_native(true);
        }
        c->ClearState();
    }

    std::mutex install_mutex;
    template<auto Method>
    std::atomic<decltype(Method)> original {};

    template<auto Method>
    bool redirect(void *object, size_t index) {
        auto **slot = *reinterpret_cast<void ***>(object) + index;
        auto *hook = reinterpret_cast<void *>(Method);
        if (*slot == hook) return true;
        auto target = reinterpret_cast<decltype(Method)>(*slot);
        if (original<Method>.load() && original<Method>.load() != target) return false;
        DWORD old {}, ignored {};
        if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) return false;
        original<Method>.store(target);
        auto *expected = reinterpret_cast<void *>(target);
        auto *previous = InterlockedCompareExchangePointer(slot, hook, expected);
        VirtualProtect(slot, sizeof(void *), old, &ignored);
        return previous == expected;
    }

    // WD2 binds object motion as the fifth G-buffer target. Keep its matching
    // depth identity on the list so a secondary view cannot supply our vectors.
    void geometry(Context *c, UINT count, RTV *const *views, ID3D11DepthStencilView *depth) {
        if (count < 5 || count > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT || !views || !views[4] || !depth) return;
        D3D11_TEXTURE2D_DESC v {}, z {};
        if (!describe(views[4], v) || v.Format != DXGI_FORMAT_R16G16_FLOAT ||
            !(v.BindFlags & D3D11_BIND_SHADER_RESOURCE) || !describe(depth, z) ||
            z.Format != DXGI_FORMAT_R32G8X24_TYPELESS || v.Width != z.Width || v.Height != z.Height) return;
        auto pass = get_pass(c);
        if (!pass) {
            pass.Attach(new (std::nothrow) Pass);
            if (!pass || FAILED(c->SetPrivateDataInterface(pass_key, pass.Get()))) return;
        }
        if (pass->prefix) return;
        depth->GetResource(&pass->geometry_depth);
        views[4]->GetResource(&pass->geometry_motion);
    }

    void targets(Context *c, UINT count, RTV *const *views, ID3D11DepthStencilView *depth) {
        original<targets>.load()(c, count, views, depth);
        geometry(c, count, views, depth);
    }

    void targets_uav(Context *c, UINT count, RTV *const *views, ID3D11DepthStencilView *depth,
                     UINT first, UINT n, ID3D11UnorderedAccessView *const *uavs, const UINT *initial) {
        original<targets_uav>.load()(c, count, views, depth, first, n, uavs, initial);
        geometry(c, count, views, depth);
    }

    HRESULT create_pixel(Device *d, const void *bytes, SIZE_T length, ID3D11ClassLinkage *link, Pixel **out) {
        auto hr = original<create_pixel>.load()(d, bytes, length, link, out);
        if (SUCCEEDED(hr) && out && *out && bytes && length >= 20) {
            // Known variants also work without reflection data.
            constexpr unsigned hashes[][4] {
                {0xe39e3531,0x0ce70d97,0xebb103e8,0x070d2d58},
                {0x6e1006a2,0xef821584,0x6a9e390e,0x034ee476},
                {0x1f5ffc71,0x395eb476,0x5803fcf1,0x9ad9f7dc},
                {0x431065d2,0x8108a0c4,0x67af51f2,0xf96f0ae2},
                {0x703e8a5e,0x8e055e02,0xe1bb94ad,0x30f6eca8}
            };
            for (unsigned i = 0; i < std::size(hashes); ++i) {
                if (!std::memcmp(static_cast<const char *>(bytes) + 4, hashes[i], 16)) {
                    const auto stage = i == 3 ? Stage::gamma : static_cast<Stage>(i);
                    (*out)->SetPrivateData(shader_key, sizeof(stage), &stage);
                    return hr;
                }
            }
            // Other SSR permutations shift both SRVs and the Viewport buffer.
            // Reflect only likely candidates, not every material in the game.
            const std::string_view code(static_cast<const char *>(bytes), length);
            constexpr auto motion = "SSR__MotionVectorTexture__TexObj__";
            constexpr auto depth = "Viewport__DepthVPSampler__TexObj__";
            constexpr auto hdr = "HDREffects__DepthTexture";
            if (!code.contains(motion) && !code.contains(hdr)) return hr;
            ComPtr<ID3D11ShaderReflection> reflection;
            if (FAILED(D3DReflect(bytes, length, IID_PPV_ARGS(&reflection)))) return hr;
            auto bound = [&](const char *resource, UINT slot) {
                D3D11_SHADER_INPUT_BIND_DESC binding {};
                return SUCCEEDED(reflection->GetResourceBindingDescByName(resource, &binding)) &&
                       binding.BindPoint == slot && binding.BindCount == 1;
            };
            Stage stage;
            if (bound(motion, 5) && bound(depth, 1) && bound("Viewport", 0)) stage = Stage::reflections_alt;
            else if (bound(motion, 7) && bound(depth, 2) && bound("Viewport", 1)) stage = Stage::reflections;
            else if (bound(hdr, 2) && bound("Viewport", 1) && bound("HDRLighting", 3)) stage = Stage::tonemap;
            else return hr;
            (*out)->SetPrivateData(shader_key, sizeof(stage), &stage);
        }
        return hr;
    }

    HRESULT finish(Context *c, BOOL restore, List **out);
    void before_draw(Context *c, UINT n) {
        if (last_gamma == c) {
            last_gamma = nullptr;
            auto pass = get_pass(c);
            // TRUE preserves the worker's bindings for the remaining draws.
            // Bypass our finish hook: both pieces belong to one submission.
            if (pass && pass->gamma && !pass->prefix &&
                FAILED(original<finish>.load()(c, TRUE, &pass->prefix))) pass->gamma.Reset();
        }
        if (n == 4) capture(c);
    }
    void draw(Context *c, UINT n, UINT start) {
        before_draw(c, n);
        original<draw>.load()(c, n, start);
    }
    void indexed(Context *c, UINT n, UINT start, INT base) {
        before_draw(c, n);
        original<indexed>.load()(c, n, start, base);
    }
    void instanced(Context *c, UINT n, UINT count, UINT start, UINT first) {
        before_draw(c, n);
        original<instanced>.load()(c, n, count, start, first);
    }
    void indexed_instanced(Context *c, UINT n, UINT count, UINT start, INT base, UINT first) {
        before_draw(c, n);
        original<indexed_instanced>.load()(c, n, count, start, base, first);
    }
    HRESULT finish(Context *c, BOOL restore, List **out) {
        auto pass = get_pass(c);
        auto hr = original<finish>.load()(c, restore, out);
        if (pass && pass->scene && last_gamma != c && !pass->prefix) pass->gamma.Reset();
        if (last_gamma == c) last_gamma = nullptr;
        if (pass) {
            if (SUCCEEDED(hr) && out && *out) {
                if (pass->prefix) {
                    pass->tail.Attach(*out);
                    *out = pass->prefix.Detach();
                }
                const auto tagged = (*out)->SetPrivateDataInterface(pass_key, pass.Get());
                if (FAILED(tagged) && pass->tail) {
                    // Never return just the first half of a split list.
                    (*out)->Release();
                    *out = nullptr;
                    hr = tagged;
                }
            }
            c->SetPrivateDataInterface(pass_key, nullptr);
        }
        return hr;
    }
    HRESULT deferred(Device *device, UINT flags, Context **out) {
        auto hr = original<deferred>.load()(device, flags, out);
        if (SUCCEEDED(hr) && out && *out) {
            std::scoped_lock guard(install_mutex);
            if (redirect<finish>(*out, 114)) {
                redirect<targets>(*out, 33);
                redirect<targets_uav>(*out, 34);
                redirect<draw>(*out, 13);
                redirect<indexed>(*out, 12);
                redirect<instanced>(*out, 21);
                redirect<indexed_instanced>(*out, 20);
            }
        }
        return hr;
    }
    void after_submit(safetyhook::Context &ctx) {
        // Disrupt calls ExecuteCommandList(list, FALSE) here. The immediate
        // context is at defaults and still under the renderer's lock.
        auto *c = reinterpret_cast<Context *>(ctx.rdi);
        auto *list = *reinterpret_cast<List **>(ctx.rbp + 0xD0);
        if (!list) return;
        auto pass = get_pass(list);
        if (!pass) return;
        // Resolve on the immediate context. The original gamma draw
        // remains intact unless we successfully replace it before HUD submission.
        static auto *history = new History;
        if (pass->geometry_motion) {
            history->geometry_depth = pass->geometry_depth;
            history->geometry_motion = pass->geometry_motion;
        }
        if (pass->viewport) {
            if (pass->velocity) {
                history->effect_depth = pass->effect_depth;
                history->effect_motion = pass->velocity;
                history->effect = pass->effect;
            }
            history->inputs = pass;
        }
        if (pass->scene) {
            resolve(c, *pass.Get(), *history);
            dlss_camera::set_resolving(!history->reset);
        }
        if (pass->tail) c->ExecuteCommandList(pass->tail.Get(), FALSE);
    }
}

void watch(Device *device) noexcept {
    std::scoped_lock guard(install_mutex);
    if (redirect<create_pixel>(device, 15) &&
        redirect<deferred>(device, 27)) {
        static std::atomic_flag logged {};
        if (!logged.test_and_set()) log::get()->info("Watching D3D11 scene submission");
    }
}
bool install(HMODULE engine) noexcept {
    // Only override the effective MSAA sample count and TXAA predicate. Leave
    // the profile's MultiSampleMode getter and serialized setting untouched.
    if (!win32::supported_engine(engine)) return false;
    wchar_t path[32768] {};
    const DWORD length = GetModuleFileNameW(nullptr, path, _countof(path));
    if (!length || length >= _countof(path)) return false;
    if (method != Method::off) {
        auto *file = std::wcsrchr(path, L'\\');
        const auto *runtime = method == Method::dlss ? L"nvngx_dlss.dll" :
                              method == Method::fsr ? L"amd_fidelityfx_dx12.dll" : L"libxess.dll";
        if (!file || (file - path) + 2 + std::wcslen(runtime) > _countof(path)) return false;
        wcscpy_s(file + 1, _countof(path) - (file + 1 - path), runtime);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            log::get()->warn("Missing {} runtime. Leaving native rendering enabled.", name());
            method = Method::off;
            if (!proxy_present::enabled) return false;
        }
    }
    auto *base = reinterpret_cast<unsigned char *>(engine);
    constexpr unsigned char samples[] {0x83,0xb9,0x8c,0x01,0,0,0,0x75,0x22,0x8b,0x81,0x84,1,0,0};
    constexpr unsigned char txaa[] {0x53,0x48,0x83,0xec,0x20,0x48,0x89,0xcb,0x48,0x8b,0x0d,0xb9,0xf1,0x17,0xfd};
    constexpr unsigned char ubi_txaa[] {0x53,0x48,0x83,0xec,0x20,0x48,0x89,0xcb,0x48,0x8b,0x0d,0x38,0xe2,0x02,0xf7};
    constexpr unsigned char plus_txaa[] {0x53,0x48,0x83,0xec,0x20,0x48,0x89,0xcb,0x48,0x8b,0x0d,0xa8,0x50,0x60,0xf4};
    constexpr unsigned char submit[] {0x48,0x8b,0x95,0xd0,0,0,0,0x45,0x31,0xc0,0x48,0x89,0xf9,
                                     0xff,0x90,0xd0,1,0,0,0x48,0x8d,0x4e,8,0xe8};
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    auto *sample_entry = base + (plus ? 0xF9EBB80 : ubi ? 0xCFCEFA0 : 0x6EAD880);
    auto *submit_site = base + (plus ? 0xFB6FC51 : ubi ? 0xD118D51 : 0x6EF08F1);
    auto *txaa_entry = base + (plus ? 0xFA2F9A1 : ubi ? 0xD006811 : 0x6EB5890);
    if (std::memcmp(sample_entry, samples, sizeof(samples)) ||
        std::memcmp(submit_site, submit, sizeof(submit)) ||
        std::memcmp(txaa_entry, plus ? plus_txaa : ubi ? ubi_txaa : txaa, sizeof(txaa))) return false;
    static safetyhook::InlineHook sample_hook, txaa_hook;
    auto off = +[](void *) -> unsigned { return 0; };
    auto a = safetyhook::InlineHook::create(sample_entry, off);
    auto b = safetyhook::InlineHook::create(txaa_entry, off);
    static safetyhook::MidHook submission;
    auto hook = safetyhook::MidHook::create(submit_site + 0x13, after_submit);
    if (!a || !b || !hook || !dlss_camera::install(engine, ratio())) return false;
    submission = std::move(*hook);
    sample_hook = std::move(*a);
    txaa_hook = std::move(*b);
    return true;
}
}
