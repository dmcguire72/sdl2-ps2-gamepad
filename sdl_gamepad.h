pragma once

#include <array>
#include <cstdint>

#include <SDL2/SDL.h>

#if !SDL_VERSION_ATLEAST(2, 0, 16)
#error This file requires SDL 2.0.16 or newer for SDL_JoystickAttachVirtualEx().
#endif

extern "C" {
#include <libpad.h>
}

namespace ps2sdl {

enum : int {
    PS2SDL_PAD_SELECT   = 0,
    PS2SDL_PAD_L3       = 1,
    PS2SDL_PAD_R3       = 2,
    PS2SDL_PAD_START    = 3,
    PS2SDL_PAD_UP       = 4,
    PS2SDL_PAD_RIGHT    = 5,
    PS2SDL_PAD_DOWN     = 6,
    PS2SDL_PAD_LEFT     = 7,
    PS2SDL_PAD_L2       = 8,
    PS2SDL_PAD_R2       = 9,
    PS2SDL_PAD_L1       = 10,
    PS2SDL_PAD_R1       = 11,
    PS2SDL_PAD_TRIANGLE = 12,
    PS2SDL_PAD_CIRCLE   = 13,
    PS2SDL_PAD_CROSS    = 14,
    PS2SDL_PAD_SQUARE   = 15,
    PS2SDL_PAD_COUNT    = 16,
};

enum : int {
    PS2SDL_CONTROLLER_BUTTON_CROSS    = SDL_CONTROLLER_BUTTON_A,
    PS2SDL_CONTROLLER_BUTTON_CIRCLE   = SDL_CONTROLLER_BUTTON_B,
    PS2SDL_CONTROLLER_BUTTON_SQUARE   = SDL_CONTROLLER_BUTTON_X,
    PS2SDL_CONTROLLER_BUTTON_TRIANGLE = SDL_CONTROLLER_BUTTON_Y,
    PS2SDL_CONTROLLER_BUTTON_SELECT   = SDL_CONTROLLER_BUTTON_BACK,
    PS2SDL_CONTROLLER_BUTTON_GUIDE    = SDL_CONTROLLER_BUTTON_GUIDE,
    PS2SDL_CONTROLLER_BUTTON_START    = SDL_CONTROLLER_BUTTON_START,
    PS2SDL_CONTROLLER_BUTTON_L3       = SDL_CONTROLLER_BUTTON_LEFTSTICK,
    PS2SDL_CONTROLLER_BUTTON_R3       = SDL_CONTROLLER_BUTTON_RIGHTSTICK,
    PS2SDL_CONTROLLER_BUTTON_L1       = SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
    PS2SDL_CONTROLLER_BUTTON_R1       = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
    PS2SDL_CONTROLLER_BUTTON_UP       = SDL_CONTROLLER_BUTTON_DPAD_UP,
    PS2SDL_CONTROLLER_BUTTON_DOWN     = SDL_CONTROLLER_BUTTON_DPAD_DOWN,
    PS2SDL_CONTROLLER_BUTTON_LEFT     = SDL_CONTROLLER_BUTTON_DPAD_LEFT,
    PS2SDL_CONTROLLER_BUTTON_RIGHT    = SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
};

Sint16 Ps2StickToSdl(unsigned char value);

Sint16 Ps2TriggerToSdl(unsigned char pressure, bool digitalPressed);

class Ps2SdlPad {
public:
    static constexpr int kNumPorts   = 2;
    static constexpr int kNumButtons = PS2SDL_PAD_COUNT;
    static constexpr int kNumAxes    = SDL_CONTROLLER_AXIS_MAX;

    Ps2SdlPad() = default;
    ~Ps2SdlPad();

    Ps2SdlPad(const Ps2SdlPad&) = delete;
    Ps2SdlPad& operator=(const Ps2SdlPad&) = delete;

    // Mixes timing from ~1000 controller queries from the EE (CPU) to the IOP
    // to generate a hardware-backed insecure PRNG seed
    std::uint32_t getIOPTimingSeed(std::uint32_t seed);

    bool init(bool keep_player1_attached = false);
    void shutdown();
    void update();

private:
    enum class Stage : std::uint8_t {
        NeedMode,
        WaitMode,
        NeedPressure,
        WaitPressure,
        Ready,
    };

    struct Port {
        void* buf = nullptr;
        bool open = false;
        Stage stage = Stage::NeedMode;

        bool dualshock_capable = false;
        bool analog = false;
        bool pressure = false;

        SDL_JoystickID instance_id = -1;
        SDL_GameController* controller = nullptr;
        SDL_Joystick* joy = nullptr;

        std::array<bool, kNumButtons> last_buttons{};
        std::array<Sint16, kNumAxes> last_axes{};
    };

    Port ports_[kNumPorts];
    bool pad_initialised_ = false;
    bool keep_player1_attached_ = false;
    Uint32 next_open_try_ = 0;

    void openPorts();
    bool pollPort(int port);
    void resetPortConfig(Port& p);
    void enterReady(int port);
    void onDisconnected(int port);
    bool configureMode(int port);
    bool configurePressure(int port);

    bool registerMapping();
    bool addMappingForDeviceIndex(int device_index);
    bool attach(int port);
    void detach(int port);
    static int findDeviceIndex(SDL_JoystickID instance_id);

    void applyStatus(int port, const struct padButtonStatus& status);
    void applyNeutral(int port);
    void applyArrays(
        int port,
        const std::array<bool, kNumButtons>& buttons,
        const std::array<Sint16, kNumAxes>& axes
    );
    std::uint32_t mixIOPTimingSeed(std::uint32_t seed, std::uint32_t elapsed, const padButtonStatus& status, unsigned char result);
};

} // namespace ps2sdl
