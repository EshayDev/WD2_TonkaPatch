#include "hooks/impulse_triggers.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <array>
#include <atomic>
#include <roapi.h>
#include <windows.gaming.input.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <safetyhook/mid_hook.hpp>

namespace {
    namespace wgi = ABI::Windows::Gaming::Input;
    using Microsoft::WRL::ComPtr;
    using Motors = std::array<float, 4>;
    constexpr auto channel = "hooks.impulse_triggers";

    float strength {};
    safetyhook::MidHook set_state, stop_all;
    uintptr_t mixer_return {}, after_call {};
    std::atomic_bool ready {};
    SRWLOCK lock = SRWLOCK_INIT;
    CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
    Motors pending {};

    // WGI doesn't expose XInput slot numbers. Keep stock vibration rather
    // than guessing which controller to drive when several are connected.
    ComPtr<wgi::IGamepad> sole_gamepad(wgi::IGamepadStatics &statics) {
        ComPtr<ABI::Windows::Foundation::Collections::IVectorView<wgi::Gamepad *>> pads;
        ComPtr<wgi::IGamepad> pad;
        unsigned count {};
        if (SUCCEEDED(statics.get_Gamepads(&pads)) && pads &&
            SUCCEEDED(pads->get_Size(&count)) && count == 1 && SUCCEEDED(pads->GetAt(0, &pad)))
            return pad;
        return {};
    }

    // Keep WinRT activation, device enumeration and Bluetooth writes off the
    // input thread. Resend sustained effects, but never replay on reconnect.
    DWORD WINAPI worker(void *) {
        Microsoft::WRL::Wrappers::RoInitializeWrapper runtime(RO_INIT_MULTITHREADED);
        ComPtr<wgi::IGamepadStatics> statics;
        const Microsoft::WRL::Wrappers::HStringReference name(RuntimeClass_Windows_Gaming_Input_Gamepad);
        if (FAILED(runtime) || FAILED(RoGetActivationFactory(name.Get(), IID_PPV_ARGS(&statics)))) {
            log::get(channel)->warn("Windows.Gaming.Input unavailable. Keeping XInput vibration.");
            return 0;
        }
        ComPtr<wgi::IGamepad> pad;
        ULONGLONG scan {}, resend {};
        Motors sent {};
        for (;;) {
            const auto now = GetTickCount64();
            if (now >= scan) {
                scan = now + 1000;
                auto next = sole_gamepad(*statics.Get());
                if (next.Get() != pad.Get()) {
                    AcquireSRWLockExclusive(&lock);
                    ready = false;
                    pending = {};
                    ReleaseSRWLockExclusive(&lock);
                    if (pad && sent != Motors{}) pad->put_Vibration({});
                    sent = {};
                    pad = std::move(next);
                    ready = pad != nullptr;
                    log::get(channel)->info("{}", pad ? "Gamepad connected" : "Using stock XInput vibration");
                }
            }
            AcquireSRWLockExclusive(&lock);
            if (pending == sent && (sent == Motors{} || now < resend)) {
                const auto due = sent == Motors{} ? scan : (std::min)(scan, resend);
                SleepConditionVariableSRW(&changed, &lock, static_cast<DWORD>(due - now), 0);
                ReleaseSRWLockExclusive(&lock);
                continue;
            }
            sent = pending;
            ReleaseSRWLockExclusive(&lock);
            resend = now + 100;
            if (pad && FAILED(pad->put_Vibration({sent[0], sent[1], sent[2], sent[3]}))) {
                AcquireSRWLockExclusive(&lock);
                ready = false;
                pending = {};
                ReleaseSRWLockExclusive(&lock);
                sent = {};
                pad.Reset();
                log::get(channel)->warn("Vibration write failed. Returning to XInput.");
            }
        }
    }

    bool publish(const Motors &motors) {
        if (!ready) return false;
        AcquireSRWLockExclusive(&lock);
        const bool active = ready;
        if (active && motors != pending) {
            pending = motors;
            WakeConditionVariable(&changed);
        }
        ReleaseSRWLockExclusive(&lock);
        return active;
    }

    bool start_worker() {
        HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (!thread) {
            log::get(channel)->warn("Cannot start vibration worker. Keeping XInput.");
            return false;
        }
        CloseHandle(thread);
        return true;
    }

    void send(safetyhook::Context &ctx) {
        static const bool started = start_worker();
        if (!started || !ready) return;

        // At the XInput call the game has gated, clamped and packed both grips.
        // The +68h virtual tail-jumps to +70h. Only the mixer call supplies
        // trigger arguments; direct two-motor calls (including stops) do not.
        const auto *grips = reinterpret_cast<const WORD *>(ctx.rdx);
        Motors motors {grips[0] / 65535.f, grips[1] / 65535.f};
        const auto *pad = reinterpret_cast<const BYTE *>(ctx.rbx);
        const auto caller = *reinterpret_cast<const uintptr_t *>(ctx.rsp + 0x28);
        if (caller == mixer_return && pad[0x19] && pad[0x24] &&
            !*reinterpret_cast<const BYTE *>(ctx.rdi + 0xE9)) {
            motors[2] = hooks::trigger_level(ctx.xmm3.f32[0], strength);
            motors[3] = hooks::trigger_level(*reinterpret_cast<const float *>(ctx.rsp + 0x50), strength);
        }
        if (!publish(motors)) return;
        // XInput would overwrite the four-channel update. Resume at the
        // success check so the driver also clears its retry flag.
        ctx.rax = ERROR_SUCCESS;
        ctx.rip = after_call;
        static std::atomic_flag reported {};
        if ((motors[2] || motors[3]) && !reported.test_and_set())
            log::get(channel)->info("Native trigger effects active: left {:.3f}, right {:.3f}", motors[2], motors[3]);
    }
}

void hooks::install_impulse_triggers(HMODULE engine, float scale) noexcept {
    auto logger = log::get(channel);
    auto *base = reinterpret_cast<unsigned char *>(engine);
    constexpr unsigned char setter[] {
        0x53,0x48,0x83,0xEC,0x20,0x31,0xC0,0x48,0x8D,0x91,0x84,0x01,0x00,0x00,0x48,
        0x89,0xCB,0x89,0x02,0x38,0x41,0x24,0x74,0x53,0x38,0x41,0x19,0x74,0x4E};
    constexpr unsigned char dispatch[] {
        0x48,0x8B,0x01,0x41,0x0F,0x28,0xD9,0x0F,0x28,0xD6,0xF3,0x44,
        0x0F,0x11,0x44,0x24,0x20,0x0F,0x28,0xCF,0xFF,0x50,0x68};
    constexpr unsigned char call[] {
        0x8B,0x4B,0x08,0xE8,0x8D,0x55,0xA0,0x01,0x3D,0xAA,0x00,0x00,0x00};
    constexpr unsigned char stop_loop[] {
        0x89,0x5D,0x30,0x48,0x8D,0x55,0x30,0x89,0xD9,0xE8,0xF3,
        0x1F,0x7E,0x03,0xFF,0xC3,0x83,0xFB,0x04,0x72,0xEE};
    constexpr unsigned char ubi_setter[] {
        0x40,0x53,0x48,0x83,0xEC,0x20,0x31,0xC0,0x48,0x8D,0x91,0x84,0x01,0x00,0x00,
        0x48,0x89,0xCB,0x89,0x02,0x38,0x41,0x24,0x74,0x49,0x38,0x41,0x19,0x74,0x44};
    constexpr unsigned char ubi_call[] {
        0x8B,0x4B,0x08,0xE8,0x76,0x29,0x35,0xF8,0x3D,0xAA,0x00,0x00,0x00};
    constexpr unsigned char ubi_stop_loop[] {
        0x89,0x5D,0x30,0x0F,0x1F,0x00,0x48,0x8D,0x55,0x30,0x89,0xD9,
        0xE8,0x65,0x1E,0x4C,0xFE,0xFF,0xC3,0x83,0xFB,0x04,0x72,0xEE};
    constexpr unsigned char plus_call[] {
        0x8B,0x4B,0x08,0xE8,0xA6,0x7D,0xAF,0xF5,0x3D,0xAA,0x00,0x00,0x00};
    constexpr unsigned char plus_stop_loop[] {
        0x89,0x5D,0x30,0x0F,0x1F,0x00,0x48,0x8D,0x55,0x30,0x89,0xD9,
        0xE8,0x15,0x7D,0x26,0xFE,0xFF,0xC3,0x83,0xFB,0x04,0x72,0xEE};
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    auto *mixer = base + (plus ? 0xCE69D4A : ubi ? 0xAA8A34A : 0x675689A);
    auto *output = base + (plus ? 0xD9026C2 : ubi ? 0xB0A7AF2 : 0x68D82CB);
    auto *loop = base + (plus ? 0x519274A : ubi ? 0x4F385FA : 0x4AFB85F);
    if (!win32::supported_engine(engine) ||
        (ubi ? std::memcmp(base + (plus ? 0xD902660 : 0xB0A7A90), ubi_setter, sizeof ubi_setter)
             : std::memcmp(base + 0x68D8260, setter, sizeof setter)) ||
        std::memcmp(mixer, dispatch, sizeof dispatch) ||
        std::memcmp(output, plus ? plus_call : ubi ? ubi_call : call, sizeof call) ||
        (ubi ? std::memcmp(loop, plus ? plus_stop_loop : ubi_stop_loop, sizeof ubi_stop_loop)
             : std::memcmp(loop, stop_loop, sizeof stop_loop))) {
        logger->warn("Unsupported build or vibration signature mismatch. Keeping XInput.");
        return;
    }
    strength = scale;
    mixer_return = reinterpret_cast<uintptr_t>(mixer + sizeof dispatch);
    after_call = reinterpret_cast<uintptr_t>(output + 8);
    // The global stop loop calls XInput directly for slots 0..3. Clear the
    // worker's sustained output once and let all four stock calls through.
    auto stop = safetyhook::MidHook::create(loop + (ubi ? 12 : 9), [](safetyhook::Context &ctx) {
        if (ctx.rcx == 0) publish({});
    });
    if (!stop) {
        logger->warn("Could not hook vibration stop. Keeping XInput.");
        return;
    }
    auto hook = safetyhook::MidHook::create(output + 3, send);
    if (!hook) {
        logger->warn("Could not hook gamepad vibration. Keeping XInput.");
        return;
    }
    stop_all = std::move(*stop);
    set_state = std::move(*hook);
    logger->info("Native four-channel vibration ready");
}
