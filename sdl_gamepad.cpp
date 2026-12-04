#include "sdl_gamepad.h"
#include "util.h"

#include <string>
#include <timer.h>

namespace ps2sdl {

namespace {

unsigned char g_pad_buffers[2][256] __attribute__((aligned(64)));

constexpr Uint16 kVendorId = 0xF2F2;
constexpr Uint16 kProductId = 0x0002;
const char* const kPadName = "PS2 DualShock2 Controller";

SDL_VirtualJoystickDesc makeDesc()
{
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = Ps2SdlPad::kNumAxes;
    desc.nbuttons = Ps2SdlPad::kNumButtons;
    desc.nhats = 0;
    desc.vendor_id = kVendorId;
    desc.product_id = kProductId;
    desc.name = kPadName;
    return desc;
}

} // namespace

Sint16 Ps2StickToSdl(unsigned char value)
{
    int v = static_cast<int>(value);

    if (v >= 128) {
        return static_cast<Sint16>(((v - 128) * 32767) / 127);
    }

    return static_cast<Sint16>(-((128 - v) * 32768) / 128);
}

Sint16 Ps2TriggerToSdl(unsigned char pressure, bool digitalPressed)
{
    if (pressure != 0) {
        return static_cast<Sint16>((static_cast<int>(pressure) * 32767) / 255);
    }

    return digitalPressed ? 32767 : 0;
}

Ps2SdlPad::~Ps2SdlPad()
{
    shutdown();
}

bool Ps2SdlPad::init(bool keep_player1_attached)
{
    if (pad_initialised_) {
        return true;
    }

    if (padInit(0) != 1) {
        return false;
    }
    pad_initialised_ = true;
    keep_player1_attached_ = keep_player1_attached;

    for (int port = 0; port < kNumPorts; ++port) {
        ports_[port] = Port{};
        ports_[port].buf = g_pad_buffers[port];
    }

    if (!registerMapping()) {
        shutdown();
        return false;
    }

    if (keep_player1_attached_ && !attach(0)) {
        shutdown();
        return false;
    }

    next_open_try_ = 0;
    return true;
}

std::uint32_t Ps2SdlPad::mixIOPTimingSeed(
    std::uint32_t seed,
    std::uint32_t elapsed,
    const padButtonStatus& status,
    unsigned char result)
{
    seed ^= elapsed + 0x9e3779b9u + (seed << 6) + (seed >> 2);

    seed ^= static_cast<std::uint32_t>(status.btns) << 16;
    seed ^= static_cast<std::uint32_t>(status.ljoy_h);
    seed ^= static_cast<std::uint32_t>(status.ljoy_v) << 8;
    seed ^= static_cast<std::uint32_t>(status.rjoy_h) << 16;
    seed ^= static_cast<std::uint32_t>(status.rjoy_v) << 24;

    seed ^= static_cast<std::uint32_t>(result);

    return seedMix(seed);
}

std::uint32_t Ps2SdlPad::getIOPTimingSeed(std::uint32_t seed)
{
    int port = -1;

    if (pad_initialised_) {
        openPorts();
        for (int i = 0; i < kNumPorts; ++i) {
            if (pollPort(i)) {
                port = i;
                break;
            }
        }
    }

    if (port < 0) {
        return seed;
    }

    padButtonStatus status{};

    for (int i = 0; i < 1024; ++i) {
        const std::uint32_t start = cpu_ticks();

        const unsigned char result = padRead(port, 0, &status);

        const std::uint32_t end = cpu_ticks();
        const std::uint32_t elapsed = end - start;

        seed = mixIOPTimingSeed(seed, elapsed, status, result);
    }

    return seed ? seed : 0x6d2b79f5u;
}

void Ps2SdlPad::shutdown()
{
    for (int port = 0; port < kNumPorts; ++port) {
        detach(port);

        Port& p = ports_[port];
        if (p.open) {
            padPortClose(port, 0);
        }
        p = Port{};
    }

    if (pad_initialised_) {
        padEnd();
        pad_initialised_ = false;
    }
}

void Ps2SdlPad::update()
{
    if (pad_initialised_) {
        openPorts();

        for (int port = 0; port < kNumPorts; ++port) {
            if (pollPort(port) && attach(port)) {
                struct padButtonStatus status;
                if (padRead(port, 0, &status) != 0) {
                    applyStatus(port, status);
                } else {
                    applyNeutral(port);
                }
            } else {
                applyNeutral(port);
            }
        }
    }

    for (int port = 0; port < kNumPorts; ++port) {
        if (ports_[port].joy != nullptr) {
            SDL_JoystickUpdate();
            break;
        }
    }
}

bool Ps2SdlPad::registerMapping()
{
    SDL_VirtualJoystickDesc desc = makeDesc();
    const int index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0) {
        return false;
    }

    const bool ok = addMappingForDeviceIndex(index);
    SDL_JoystickDetachVirtual(index);
    return ok;
}

bool Ps2SdlPad::addMappingForDeviceIndex(int device_index)
{
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(device_index);

    char guid_string[33] = {};
    SDL_JoystickGetGUIDString(guid, guid_string, sizeof(guid_string));

    std::string mapping;
    mapping += guid_string;
    mapping += ",";
    mapping += kPadName;
    mapping += ",platform:";
    mapping += SDL_GetPlatform();
    mapping +=
        ",a:b14,b:b13,x:b15,y:b12,back:b0,start:b3,leftstick:b1,rightstick:b2,"
        "leftshoulder:b10,rightshoulder:b11,dpup:b4,dpdown:b6,dpleft:b7,dpright:b5,"
        "lefttrigger:a4,righttrigger:a5,leftx:a0,lefty:a1,rightx:a2,righty:a3";

    return SDL_GameControllerAddMapping(mapping.c_str()) >= 0;
}

bool Ps2SdlPad::attach(int port)
{
    Port& p = ports_[port];

    if (p.joy != nullptr) {
        return true;
    }

    SDL_VirtualJoystickDesc desc = makeDesc();
    const int index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0) {
        return false;
    }

    p.instance_id = SDL_JoystickGetDeviceInstanceID(index);

    p.controller = SDL_GameControllerOpen(index);
    if (p.controller != nullptr) {
        p.joy = SDL_GameControllerGetJoystick(p.controller);
    } else {
        p.joy = SDL_JoystickOpen(index);
    }

    if (p.joy == nullptr) {
        detach(port);
        return false;
    }

    SDL_JoystickSetPlayerIndex(p.joy, port);

    for (int b = 0; b < kNumButtons; ++b) {
        SDL_JoystickSetVirtualButton(p.joy, b, SDL_RELEASED);
    }
    for (int a = 0; a < kNumAxes; ++a) {
        SDL_JoystickSetVirtualAxis(p.joy, a, 0);
    }

    p.last_buttons.fill(false);
    p.last_axes.fill(0);

    return true;
}

void Ps2SdlPad::detach(int port)
{
    Port& p = ports_[port];

    if (p.controller != nullptr) {
        SDL_GameControllerClose(p.controller);
    } else if (p.joy != nullptr) {
        SDL_JoystickClose(p.joy);
    }
    p.controller = nullptr;
    p.joy = nullptr;

    if (p.instance_id >= 0) {
        const int index = findDeviceIndex(p.instance_id);
        if (index >= 0) {
            SDL_JoystickDetachVirtual(index);
        }
        p.instance_id = -1;
    }

    p.last_buttons.fill(false);
    p.last_axes.fill(0);
}

int Ps2SdlPad::findDeviceIndex(SDL_JoystickID instance_id)
{
    const int count = SDL_NumJoysticks();
    for (int i = 0; i < count; ++i) {
        if (SDL_JoystickGetDeviceInstanceID(i) == instance_id) {
            return i;
        }
    }
    return -1;
}

void Ps2SdlPad::openPorts()
{
    const Uint32 now = SDL_GetTicks();
    if (now < next_open_try_) {
        return;
    }

    for (int port = 0; port < kNumPorts; ++port) {
        Port& p = ports_[port];
        if (!p.open && p.buf != nullptr) {
            if (padPortOpen(port, 0, p.buf) != 0) {
                p.open = true;
                resetPortConfig(p);
            }
        }
    }

    next_open_try_ = now + 250;
}

void Ps2SdlPad::resetPortConfig(Port& p)
{
    p.stage = Stage::NeedMode;
    p.dualshock_capable = false;
    p.analog = false;
    p.pressure = false;
}

void Ps2SdlPad::onDisconnected(int port)
{
    Port& p = ports_[port];

    resetPortConfig(p);

    if (port == 0 && keep_player1_attached_) {
        applyNeutral(port);
    } else {
        detach(port);
    }
}

void Ps2SdlPad::enterReady(int port)
{
    Port& p = ports_[port];

    p.analog = (padInfoMode(port, 0, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK);
    p.stage = Stage::Ready;
}

bool Ps2SdlPad::pollPort(int port)
{
    Port& p = ports_[port];

    if (!p.open) {
        return false;
    }

    const int state = padGetState(port, 0);

    if (state == PAD_STATE_DISCONN) {
        onDisconnected(port);
        return false;
    }

    if (state != PAD_STATE_STABLE) {
        return false;
    }

    switch (p.stage) {
    case Stage::NeedMode:
        if (configureMode(port)) {
            p.stage = Stage::WaitMode;
        }
        return false;

    case Stage::WaitMode:
        if (padGetReqState(port, 0) == PAD_RSTAT_BUSY) {
            return false;
        }
        if (p.dualshock_capable) {
            p.stage = Stage::NeedPressure;
        } else {
            enterReady(port);
        }
        return false;

    case Stage::NeedPressure:
        if (configurePressure(port)) {
            p.stage = Stage::WaitPressure;
        } else {
            enterReady(port);
        }
        return false;

    case Stage::WaitPressure: {
        const int req = padGetReqState(port, 0);
        if (req == PAD_RSTAT_BUSY) {
            return false;
        }
        p.pressure = (req == PAD_RSTAT_COMPLETE);
        enterReady(port);
        return false;
    }

    case Stage::Ready:
        return true;
    }

    return false;
}

bool Ps2SdlPad::configureMode(int port)
{
    Port& p = ports_[port];
    p.dualshock_capable = false;

    const int modes = padInfoMode(port, 0, PAD_MODETABLE, -1);
    for (int i = 0; i < modes; ++i) {
        if (padInfoMode(port, 0, PAD_MODETABLE, i) == PAD_TYPE_DUALSHOCK) {
            p.dualshock_capable = true;
            break;
        }
    }

    if (p.dualshock_capable) {
        return padSetMainMode(port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) != 0;
    }
    return padSetMainMode(port, 0, PAD_MMODE_DIGITAL, PAD_MMODE_UNLOCK) != 0;
}

bool Ps2SdlPad::configurePressure(int port)
{
    Port& p = ports_[port];
    p.pressure = false;

    if (p.dualshock_capable && padInfoPressMode(port, 0) != 0) {
        return padEnterPressMode(port, 0) != 0;
    }
    return false;
}

void Ps2SdlPad::applyStatus(int port, const struct padButtonStatus& status)
{
    const Port& p = ports_[port];
    const uint16_t mask = static_cast<uint16_t>(0xFFFF ^ status.btns);

    std::array<bool, kNumButtons> buttons{};
    std::array<Sint16, kNumAxes> axes{};

    buttons[PS2SDL_PAD_SELECT]   = (mask & PAD_SELECT) != 0;
    buttons[PS2SDL_PAD_L3]       = (mask & PAD_L3) != 0;
    buttons[PS2SDL_PAD_R3]       = (mask & PAD_R3) != 0;
    buttons[PS2SDL_PAD_START]    = (mask & PAD_START) != 0;
    buttons[PS2SDL_PAD_UP]       = (mask & PAD_UP) != 0;
    buttons[PS2SDL_PAD_RIGHT]    = (mask & PAD_RIGHT) != 0;
    buttons[PS2SDL_PAD_DOWN]     = (mask & PAD_DOWN) != 0;
    buttons[PS2SDL_PAD_LEFT]     = (mask & PAD_LEFT) != 0;
    buttons[PS2SDL_PAD_L2]       = (mask & PAD_L2) != 0;
    buttons[PS2SDL_PAD_R2]       = (mask & PAD_R2) != 0;
    buttons[PS2SDL_PAD_L1]       = (mask & PAD_L1) != 0;
    buttons[PS2SDL_PAD_R1]       = (mask & PAD_R1) != 0;
    buttons[PS2SDL_PAD_TRIANGLE] = (mask & PAD_TRIANGLE) != 0;
    buttons[PS2SDL_PAD_CIRCLE]   = (mask & PAD_CIRCLE) != 0;
    buttons[PS2SDL_PAD_CROSS]    = (mask & PAD_CROSS) != 0;
    buttons[PS2SDL_PAD_SQUARE]   = (mask & PAD_SQUARE) != 0;

    if (p.analog) {
        axes[SDL_CONTROLLER_AXIS_LEFTX]  = Ps2StickToSdl(status.ljoy_h);
        axes[SDL_CONTROLLER_AXIS_LEFTY]  = Ps2StickToSdl(status.ljoy_v);
        axes[SDL_CONTROLLER_AXIS_RIGHTX] = Ps2StickToSdl(status.rjoy_h);
        axes[SDL_CONTROLLER_AXIS_RIGHTY] = Ps2StickToSdl(status.rjoy_v);
    }

    const unsigned char l2p = p.pressure ? status.l2_p : 0;
    const unsigned char r2p = p.pressure ? status.r2_p : 0;

    axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT] =
        Ps2TriggerToSdl(l2p, (mask & PAD_L2) != 0);
    axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] =
        Ps2TriggerToSdl(r2p, (mask & PAD_R2) != 0);

    applyArrays(port, buttons, axes);
}

void Ps2SdlPad::applyNeutral(int port)
{
    std::array<bool, kNumButtons> buttons{};
    std::array<Sint16, kNumAxes> axes{};

    applyArrays(port, buttons, axes);
}

void Ps2SdlPad::applyArrays(
    int port,
    const std::array<bool, kNumButtons>& buttons,
    const std::array<Sint16, kNumAxes>& axes
)
{
    Port& p = ports_[port];

    if (p.joy == nullptr) {
        return;
    }

    for (int b = 0; b < kNumButtons; ++b) {
        if (buttons[b] != p.last_buttons[b]) {
            SDL_JoystickSetVirtualButton(
                p.joy,
                b,
                buttons[b] ? SDL_PRESSED : SDL_RELEASED
            );
        }
    }

    for (int a = 0; a < kNumAxes; ++a) {
        if (axes[a] != p.last_axes[a]) {
            SDL_JoystickSetVirtualAxis(p.joy, a, axes[a]);
        }
    }

    p.last_buttons = buttons;
    p.last_axes = axes;
}

} // namespace ps2sdl