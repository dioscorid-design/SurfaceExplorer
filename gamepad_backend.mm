// gamepad_backend.mm - Il backend del pad (vedi gamepad.h). Su macOS, iPadOS e
// iOS il framework GameController, che riconosce i pad Xbox, PlayStation
// (DualShock 4, DualSense), Switch Pro e MFi. Su Linux SDL3, se la build lo
// trova (SE_GAMEPAD_SDL3, CMakeLists.txt). Altrove, o senza SDL3, nessun pad:
// il ripiego in fondo. Fuori da Apple il file e' compilato come C++, cosi'
// Gamepad non ha #ifdef. Windows (SDL3) e Android (Java + JNI) verranno qui.
#include "gamepad.h"

#if defined(SE_GAMEPAD_SDL3)

#include <QTimer>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace {

// Ogni quanto si cercano i pad collegati o scollegati (ms): a pad assente il
// timer di Gamepad e' fermo, quindi il backend deve guardare da se'.
constexpr int kWatchMs = 500;
// Oltre questo valore un asse vale come "pad toccato" (meta' corsa: la deriva
// di uno stick consumato non ruba il comando).
constexpr int kTouchedAxis = 16384;

// Serve un pad con due stick e i grilletti, come col backend di Apple.
bool isComplete(SDL_Gamepad *g)
{
    for (SDL_GamepadAxis a : { SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY,
                               SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY,
                               SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER }) {
        if (!SDL_GamepadHasAxis(g, a)) return false;
    }
    return true;
}

// I pulsanti per posizione, come GameController: SOUTH e' quello in basso.
SDL_GamepadButton sdlButton(GamepadButton b)
{
    switch (b) {
    case GamepadButton::Cross:    return SDL_GAMEPAD_BUTTON_SOUTH;
    case GamepadButton::Circle:   return SDL_GAMEPAD_BUTTON_EAST;
    case GamepadButton::Square:   return SDL_GAMEPAD_BUTTON_WEST;
    case GamepadButton::Triangle: return SDL_GAMEPAD_BUTTON_NORTH;
    case GamepadButton::L1:       return SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
    case GamepadButton::R1:       return SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    case GamepadButton::L3:       return SDL_GAMEPAD_BUTTON_LEFT_STICK;
    case GamepadButton::R3:       return SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    case GamepadButton::Up:       return SDL_GAMEPAD_BUTTON_DPAD_UP;
    case GamepadButton::Down:     return SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    case GamepadButton::Left:     return SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    case GamepadButton::Right:    return SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    case GamepadButton::Options:  return SDL_GAMEPAD_BUTTON_START;
    case GamepadButton::Create:   return SDL_GAMEPAD_BUTTON_BACK;
    case GamepadButton::Count:    break;
    }
    return SDL_GAMEPAD_BUTTON_INVALID;
}

} // namespace

struct GamepadBackend::Impl {
    bool ready = false;
    std::vector<SDL_Gamepad *> pads;
    // Il pad in uso: l'ultimo toccato, altrimenti il primo collegato.
    SDL_JoystickID current = 0;
    QTimer watch;

    SDL_Gamepad *find(SDL_JoystickID id) const
    {
        for (SDL_Gamepad *g : pads) {
            if (SDL_GetGamepadID(g) == id) return g;
        }
        return nullptr;
    }

    // Smaltisce gli eventi di SDL (che aggiornano anche lo stato dei pad).
    // Vero se il pad in uso e' cambiato.
    bool pump()
    {
        if (!ready) return false;
        const SDL_JoystickID before = current;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_GAMEPAD_ADDED:
                if (!find(e.gdevice.which)) {
                    if (SDL_Gamepad *g = SDL_OpenGamepad(e.gdevice.which)) {
                        if (isComplete(g)) pads.push_back(g);
                        else SDL_CloseGamepad(g);
                    }
                }
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (SDL_Gamepad *g = find(e.gdevice.which)) {
                    pads.erase(std::find(pads.begin(), pads.end(), g));
                    SDL_CloseGamepad(g);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (find(e.gbutton.which)) current = e.gbutton.which;
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (std::abs(int(e.gaxis.value)) > kTouchedAxis && find(e.gaxis.which)) current = e.gaxis.which;
                break;
            default:
                break;
            }
        }
        if (!find(current)) current = pads.empty() ? 0 : SDL_GetGamepadID(pads.front());
        return current != before;
    }
};

GamepadBackend::GamepadBackend(std::function<void()> changed)
    : d(std::make_unique<Impl>())
{
    // SIGINT e SIGTERM restano dell'applicazione, non di SDL.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    d->ready = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (!d->ready) {
        qWarning("Gamepad: SDL3 non parte (%s)", SDL_GetError());
        return;
    }
    Impl *impl = d.get();
    QObject::connect(&d->watch, &QTimer::timeout, &d->watch, [impl, changed] {
        if (impl->pump() && changed) changed();
    });
    d->watch.start(kWatchMs);
}

GamepadBackend::~GamepadBackend()
{
    if (!d->ready) return;
    d->watch.stop();
    for (SDL_Gamepad *g : d->pads) SDL_CloseGamepad(g);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

GamepadState GamepadBackend::read() const
{
    GamepadState s;
    d->pump();
    SDL_Gamepad *g = d->find(d->current);
    if (!g) return s;
    s.connected = true;
    const char *name = SDL_GetGamepadName(g);
    s.name = name ? QString::fromUtf8(name) : QStringLiteral("Game controller");
    const auto axis = [g](SDL_GamepadAxis a) {
        return std::max(-1.0f, float(SDL_GetGamepadAxis(g, a)) / float(SDL_JOYSTICK_AXIS_MAX));
    };
    // In SDL la y degli stick cresce verso il basso, in GamepadState verso l'alto.
    s.leftStick = QPointF(axis(SDL_GAMEPAD_AXIS_LEFTX), -axis(SDL_GAMEPAD_AXIS_LEFTY));
    s.rightStick = QPointF(axis(SDL_GAMEPAD_AXIS_RIGHTX), -axis(SDL_GAMEPAD_AXIS_RIGHTY));
    s.leftTrigger = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    s.rightTrigger = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    for (int k = 0; k < int(GamepadButton::Count); ++k) {
        if (SDL_GetGamepadButton(g, sdlButton(GamepadButton(k)))) s.buttons |= 1u << k;
    }
    return s;
}

#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>

struct GamepadBackend::Impl {
    // Gli osservatori delle notifiche (trattenuti: il file e' senza ARC).
    id connectObserver = nil;
    id disconnectObserver = nil;
    id currentObserver = nil;
    // Spento dal distruttore: una notifica gia' in coda sulla main queue non
    // chiama piu' un Gamepad distrutto.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

namespace {

// Gli stick e i grilletti di un controller: dal profilo esteso (DualSense,
// Xbox e simili) o, se non l'ha, per nome dal profilo fisico. Falso se gli
// manca qualcosa.
// I pulsanti possono mancare (L3 e R3 non li hanno tutti i pad): nil, mai
// premuti.
struct Inputs {
    GCControllerDirectionPad *left = nil, *right = nil;
    GCControllerButtonInput *leftTrigger = nil, *rightTrigger = nil;
    GCControllerButtonInput *buttons[int(GamepadButton::Count)] = {};
};
bool inputsOf(GCController *c, Inputs *in)
{
    *in = Inputs();
    GCControllerButtonInput **b = in->buttons;
    if (GCExtendedGamepad *g = c.extendedGamepad) {
        in->left = g.leftThumbstick;
        in->right = g.rightThumbstick;
        in->leftTrigger = g.leftTrigger;
        in->rightTrigger = g.rightTrigger;
        b[int(GamepadButton::Cross)] = g.buttonA;
        b[int(GamepadButton::Circle)] = g.buttonB;
        b[int(GamepadButton::Square)] = g.buttonX;
        b[int(GamepadButton::Triangle)] = g.buttonY;
        b[int(GamepadButton::L1)] = g.leftShoulder;
        b[int(GamepadButton::R1)] = g.rightShoulder;
        b[int(GamepadButton::L3)] = g.leftThumbstickButton;
        b[int(GamepadButton::R3)] = g.rightThumbstickButton;
        b[int(GamepadButton::Up)] = g.dpad.up;
        b[int(GamepadButton::Down)] = g.dpad.down;
        b[int(GamepadButton::Left)] = g.dpad.left;
        b[int(GamepadButton::Right)] = g.dpad.right;
        b[int(GamepadButton::Options)] = g.buttonMenu;
        b[int(GamepadButton::Create)] = g.buttonOptions;
    } else {
        GCPhysicalInputProfile *p = c.physicalInputProfile;
        in->left = p.dpads[GCInputLeftThumbstick];
        in->right = p.dpads[GCInputRightThumbstick];
        in->leftTrigger = p.buttons[GCInputLeftTrigger];
        in->rightTrigger = p.buttons[GCInputRightTrigger];
        b[int(GamepadButton::Cross)] = p.buttons[GCInputButtonA];
        b[int(GamepadButton::Circle)] = p.buttons[GCInputButtonB];
        b[int(GamepadButton::Square)] = p.buttons[GCInputButtonX];
        b[int(GamepadButton::Triangle)] = p.buttons[GCInputButtonY];
        b[int(GamepadButton::L1)] = p.buttons[GCInputLeftShoulder];
        b[int(GamepadButton::R1)] = p.buttons[GCInputRightShoulder];
        b[int(GamepadButton::L3)] = p.buttons[GCInputLeftThumbstickButton];
        b[int(GamepadButton::R3)] = p.buttons[GCInputRightThumbstickButton];
        if (GCControllerDirectionPad *d = p.dpads[GCInputDirectionPad]) {
            b[int(GamepadButton::Up)] = d.up;
            b[int(GamepadButton::Down)] = d.down;
            b[int(GamepadButton::Left)] = d.left;
            b[int(GamepadButton::Right)] = d.right;
        }
        b[int(GamepadButton::Options)] = p.buttons[GCInputButtonMenu];
        b[int(GamepadButton::Create)] = p.buttons[GCInputButtonOptions];
    }
    return in->left && in->right && in->leftTrigger && in->rightTrigger;
}

// Il pad in uso: l'ultimo toccato (GCController.current), altrimenti il primo
// con due stick e i grilletti.
GCController *activeController(Inputs *in)
{
    GCController *current = GCController.current;
    if (current && inputsOf(current, in)) return current;
    for (GCController *c in GCController.controllers) {
        if (inputsOf(c, in)) return c;
    }
    return nil;
}

} // namespace

GamepadBackend::GamepadBackend(std::function<void()> changed)
    : d(std::make_unique<Impl>())
{
    @autoreleasepool {
        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        NSOperationQueue *main = [NSOperationQueue mainQueue];
        const std::shared_ptr<bool> alive = d->alive;
        void (^handler)(NSNotification *) = ^(NSNotification *) {
            if (*alive && changed) changed();
        };
        d->connectObserver = [[nc addObserverForName:GCControllerDidConnectNotification
                                              object:nil queue:main usingBlock:handler] retain];
        d->disconnectObserver = [[nc addObserverForName:GCControllerDidDisconnectNotification
                                                 object:nil queue:main usingBlock:handler] retain];
        // Con due pad collegati, quello in uso cambia toccandone un altro.
        d->currentObserver = [[nc addObserverForName:GCControllerDidBecomeCurrentNotification
                                              object:nil queue:main usingBlock:handler] retain];
    }
}

GamepadBackend::~GamepadBackend()
{
    *d->alive = false;
    @autoreleasepool {
        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        for (id observer : { d->connectObserver, d->disconnectObserver, d->currentObserver }) {
            if (!observer) continue;
            [nc removeObserver:observer];
            [observer release];
        }
    }
}

GamepadState GamepadBackend::read() const
{
    GamepadState s;
    @autoreleasepool {
        Inputs in;
        if (GCController *c = activeController(&in)) {
            s.connected = true;
            s.name = c.vendorName ? QString::fromNSString(c.vendorName) : QStringLiteral("Game controller");
            s.leftStick = QPointF(in.left.xAxis.value, in.left.yAxis.value);
            s.rightStick = QPointF(in.right.xAxis.value, in.right.yAxis.value);
            s.leftTrigger = in.leftTrigger.value;
            s.rightTrigger = in.rightTrigger.value;
            for (int k = 0; k < int(GamepadButton::Count); ++k) {
                if (in.buttons[k] && in.buttons[k].pressed) s.buttons |= 1u << k;
            }
        }
    }
    return s;
}

#else

// Nessun pad su questa piattaforma (per ora), o SDL3 assente alla compilazione.
struct GamepadBackend::Impl {};

GamepadBackend::GamepadBackend(std::function<void()>)
    : d(std::make_unique<Impl>())
{
}

GamepadBackend::~GamepadBackend() = default;

GamepadState GamepadBackend::read() const
{
    return GamepadState();
}

#endif
