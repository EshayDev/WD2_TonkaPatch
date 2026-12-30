#include "hooks/dlss_backend.hpp"
#include "hooks/fsr_sr.hpp"
#include "hooks/xess_sr.hpp"

#include <cmath>
#include <cwchar>
#include <d3d11_1.h>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>
#include <wrl/client.h>

#include "logger.hpp"

namespace hooks::dlss {
    namespace {
        using Microsoft::WRL::ComPtr;

        struct Settings {
            UINT width, height, target_width, target_height;
            NVSDK_NGX_PerfQuality_Value quality;
            char preset_hint;
            int flags;
            bool operator==(const Settings &) const = default;
        };

        // Explicit lifetime: no driver calls from static destructors under loader lock.
        struct Backend {
            Method active = Method::off;
            ID3D11Device *device = nullptr;
            ID3DDeviceContextState *state = nullptr;
            NVSDK_NGX_Parameter *params = nullptr;
            NVSDK_NGX_Handle *feature = nullptr;
            Settings settings {};
            bool initialized = false;
            bool ready = false;
            bool reset = true;
        } backend;

        // Isolate all stages, including UAVs and D3D11.1 constant-buffer ranges.
        struct ScopedState {
            ID3D11DeviceContext1 *context;
            ComPtr<ID3DDeviceContextState> previous;

            explicit ScopedState(ID3D11DeviceContext1 *ctx) : context(ctx) {
                context->SwapDeviceContextState(backend.state, &previous);
            }
            ~ScopedState() {
                context->ClearState(); // Don't keep the game's textures bound between frames.
                context->SwapDeviceContextState(previous.Get(), nullptr);
            }
        };

        bool describe(ID3D11Texture2D *texture, ID3D11Device *device, UINT binding,
                      D3D11_TEXTURE2D_DESC &desc) {
            if (!texture) return false;
            ComPtr<ID3D11Device> owner;
            texture->GetDevice(&owner);
            texture->GetDesc(&desc);
            return owner.Get() == device && desc.SampleDesc.Count == 1 && desc.ArraySize == 1 &&
                   (desc.BindFlags & binding) != 0;
        }

        bool validate(ID3D11Device *device, const Frame &f, Settings &s) {
            D3D11_TEXTURE2D_DESC color, depth, motion, output;
            if (f.output == f.color || f.output == f.depth || f.output == f.motion ||
                !describe(f.color, device, D3D11_BIND_SHADER_RESOURCE, color) ||
                !describe(f.depth, device, D3D11_BIND_SHADER_RESOURCE, depth) ||
                !describe(f.motion, device, D3D11_BIND_SHADER_RESOURCE, motion) ||
                !describe(f.output, device, D3D11_BIND_UNORDERED_ACCESS, output)) return false;

            s.width = f.width ? f.width : color.Width;
            s.height = f.height ? f.height : color.Height;
            s.target_width = output.Width;
            s.target_height = output.Height;
            if (s.width > color.Width || s.height > color.Height ||
                s.width > depth.Width || s.height > depth.Height ||
                motion.Width < (f.full_res_motion ? output.Width : s.width) ||
                motion.Height < (f.full_res_motion ? output.Height : s.height) ||
                !std::isfinite(f.jitter_x) || !std::isfinite(f.jitter_y) ||
                !std::isfinite(f.mv_scale_x) || !std::isfinite(f.mv_scale_y) ||
                f.mv_scale_x == 0 || f.mv_scale_y == 0 ||
                !std::isfinite(f.pre_exposure) || f.pre_exposure <= 0) return false;

            if (f.mode == Mode::dlaa) {
                if (s.width != output.Width || s.height != output.Height) return false;
            } else if (s.width >= output.Width || s.height >= output.Height) {
                return false; // A native resolve is never a successful SR frame.
            }
            // WD2 prepares full, tightly sized textures with unjittered motion in render pixels.
            if (method != Method::dlss)
                return (method == Method::xess || (f.mode != Mode::ultra_quality &&
                        f.mode != Mode::ultra_quality_plus)) &&
                       s.width == color.Width && s.height == color.Height &&
                       !f.full_res_motion && !f.jittered_motion &&
                       f.mv_scale_x == 1 && f.mv_scale_y == 1 && f.pre_exposure == 1;
            s.preset_hint = preset;
            switch (f.mode) {
            case Mode::dlaa: s.quality = NVSDK_NGX_PerfQuality_Value_DLAA; break;
            case Mode::quality: s.quality = NVSDK_NGX_PerfQuality_Value_MaxQuality; break;
            case Mode::balanced: s.quality = NVSDK_NGX_PerfQuality_Value_Balanced; break;
            case Mode::performance: s.quality = NVSDK_NGX_PerfQuality_Value_MaxPerf; break;
            case Mode::ultra_performance: s.quality = NVSDK_NGX_PerfQuality_Value_UltraPerformance; break;
            default: return false;
            }
            s.flags = NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
            if (f.hdr) s.flags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
            if (!f.full_res_motion) s.flags |= NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
            if (f.jittered_motion) s.flags |= NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
            if (f.inverted_depth) s.flags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
            return true;
        }

        bool failed(const char *stage, NVSDK_NGX_Result result) {
            log::get()->warn("DLSS {} failed ({:#x}), using stock resolve", stage, unsigned(result));
            return false;
        }

        bool initialize() {
            static wchar_t directory[32768];
            static const wchar_t *path = directory;
            const auto length = GetModuleFileNameW(nullptr, directory, 32768);
            if (!length || length >= 32768) return false;
            auto *slash = std::wcsrchr(directory, L'\\');
            if (!slash) return false;
            *slash = 0;
            NVSDK_NGX_FeatureCommonInfo info {};
            info.PathListInfo.Path = &path;
            info.PathListInfo.Length = 1;
            // NGX requires a callback even with logging off when other sinks are disabled.
            info.LoggingInfo.LoggingCallback = [](const char *, NVSDK_NGX_Logging_Level,
                                                   NVSDK_NGX_Feature) {};
            info.LoggingInfo.DisableOtherLoggingSinks = true;
            info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
            auto result = NVSDK_NGX_D3D11_Init_with_ProjectID(
                "0e5adbef-d555-4430-8ab0-494d60a83591", NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                "1.0", directory, backend.device, &info);
            if (result != NVSDK_NGX_Result_Success) return failed("init", result);
            backend.initialized = true;
            result = NVSDK_NGX_D3D11_GetCapabilityParameters(&backend.params);
            if (result != NVSDK_NGX_Result_Success || !backend.params)
                return failed("capability query", result);
            int available = 0, update = 0;
            backend.params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
            backend.params->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &update);
            if (!available || update) {
                log::get()->warn("DLSS unavailable (driver update required: {})", update);
                return false;
            }
            return true;
        }

        void release_feature() {
            if (backend.feature) NVSDK_NGX_D3D11_ReleaseFeature(backend.feature);
            backend.feature = nullptr;
            backend.reset = true;
        }

        bool resolve(ID3D11DeviceContext *ctx, const Frame &f, const Settings &s) {
            const bool changed = backend.settings != s;
            if (changed) {
                release_feature();
                backend.settings = s;
                NVSDK_NGX_DLSS_Create_Params create {};
                create.Feature.InWidth = s.width;
                create.Feature.InHeight = s.height;
                create.Feature.InTargetWidth = s.target_width;
                create.Feature.InTargetHeight = s.target_height;
                create.Feature.InPerfQualityValue = s.quality;
                create.InFeatureCreateFlags = s.flags;
                const unsigned hint = s.preset_hint ? unsigned(s.preset_hint - 'A' + 1) : 0;
                for (const char *key : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                                        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                                        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                                        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                                        NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance})
                    backend.params->Set(key, hint);
                NVSDK_NGX_Handle *handle = nullptr;
                const auto result = NGX_D3D11_CREATE_DLSS_EXT(ctx, &handle, backend.params, &create);
                if (result != NVSDK_NGX_Result_Success || !handle) return failed("create", result);
                backend.feature = handle;
            }

            NVSDK_NGX_D3D11_DLSS_Eval_Params eval {};
            eval.Feature.pInColor = f.color;
            eval.Feature.pInOutput = f.output;
            eval.pInDepth = f.depth;
            eval.pInMotionVectors = f.motion;
            eval.InRenderSubrectDimensions = {s.width, s.height};
            eval.InJitterOffsetX = f.jitter_x;
            eval.InJitterOffsetY = f.jitter_y;
            eval.InMVScaleX = f.mv_scale_x;
            eval.InMVScaleY = f.mv_scale_y;
            eval.InReset = f.reset || backend.reset;
            eval.InPreExposure = f.pre_exposure;
            const auto result = NGX_D3D11_EVALUATE_DLSS_EXT(ctx, backend.feature, backend.params, &eval);
            if (result != NVSDK_NGX_Result_Success) {
                release_feature();
                return failed("evaluate", result);
            }
            backend.reset = false;
            if (changed)
                log::get()->info("DLSS evaluated {}x{} -> {}x{} (NGX quality {}, flags {:#x}, preset hint {})",
                                 s.width, s.height, s.target_width, s.target_height,
                                 int(s.quality), s.flags, s.preset_hint ? s.preset_hint : '-');
            return true;
        }
    }

    void shutdown() noexcept {
        if (backend.active == Method::fsr || backend.active == Method::xess) {
            fsr_sr::shutdown(); // Drain the shared queue before releasing XeSS.
            xess_sr::shutdown();
        }
        release_feature();
        if (backend.params) NVSDK_NGX_D3D11_DestroyParameters(backend.params);
        if (backend.initialized) NVSDK_NGX_D3D11_Shutdown1(backend.device);
        if (backend.state) backend.state->Release();
        if (backend.device) backend.device->Release();
        backend = {};
    }

    bool evaluate(ID3D11DeviceContext *context, const Frame &frame, bool clean_context) noexcept try {
        if (method != backend.active) shutdown();
        if (method == Method::off) return false;
        if (!context || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) {
            backend.reset = true;
            return false;
        }
        ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        Settings settings {};
        if (!validate(device.Get(), frame, settings)) {
            backend.reset = true;
            return false;
        }
        const bool first = device.Get() != backend.device;
        if (first) {
            shutdown();
            backend.active = method;
            backend.device = device.Detach();
        } else if (!backend.ready || (method == Method::dlss && !backend.feature &&
                                      settings == backend.settings)) {
            return false; // Don't retry a failed driver or feature every frame.
        }
        if (method != Method::dlss) {
            // Only copies and fence operations touch D3D11. No pipeline state is changed.
            Frame input = frame;
            input.reset |= backend.reset;
            const auto record = method == Method::xess ? xess_sr::record : nullptr;
            backend.ready = fsr_sr::evaluate(context, input, record);
            if (!backend.ready) {
                xess_sr::shutdown();
                log::get()->warn("DX12 SR unavailable, using stock resolve");
            }
            backend.reset = !backend.ready;
            return backend.ready;
        }
        if (!clean_context && !backend.state) {
            ComPtr<ID3D11Device1> dev;
            const auto level = backend.device->GetFeatureLevel();
            if (FAILED(backend.device->QueryInterface(IID_PPV_ARGS(&dev))) ||
                FAILED(dev->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION,
                    __uuidof(ID3D11Device), nullptr, &backend.state))) {
                log::get()->warn("DLSS requires D3D11.1 context state isolation");
                return false;
            }
        }
        if (clean_context) {
            // ExecuteCommandList(FALSE) leaves a clean context. Do not swap the
            // runtime's own state object out from under third-party overlays.
            if (first) backend.ready = initialize();
            const bool ok = backend.ready && resolve(context, frame, settings);
            context->ClearState();
            return ok;
        }
        ComPtr<ID3D11DeviceContext1> ctx;
        if (FAILED(context->QueryInterface(IID_PPV_ARGS(&ctx)))) return false;
        ScopedState isolated(ctx.Get());
        if (first) backend.ready = initialize();
        return backend.ready && resolve(context, frame, settings);
    } catch (...) {
        backend.reset = true;
        return false;
    }
}
