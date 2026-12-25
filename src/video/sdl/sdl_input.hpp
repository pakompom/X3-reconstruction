#pragma once

#include "video/display.hpp"

#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include "video/touch/controls.hpp"

#include <deque>
#endif

namespace x3::video {

class SDLInput {
public:
    explicit SDLInput(Display& display) : display_(display), input_(display.input) {}

    ~SDLInput();
    void initialize(SDL_Window*, const system::SystemState&);
    void close();
    bool xboxPadConnected() const;
    void poll();
    void grab(bool enabled);
#ifdef __ANDROID__
    void drawTouchControls(std::vector<touch::Vertex>& out);
#endif

private:
    Display& display_;
    InputState& input_;
    SDL_Window* window_{};
    SDL_Joystick* joystick_{};
    SDL_Gamepad* gamepad_{};
    bool mappedAxes_{};
    bool mappedButtons_{};
    const system::SystemState* settings_{};
    std::array<int, 8> axes_{};
    int buttonCount_{};
    unsigned heldMouse_{};
    double remainderX_{};
    double remainderY_{};
    double wheelRemainder_{};
    std::array<std::array<char, 5>, SDL_SCANCODE_COUNT> scanText_{};
    bool resetButtons_{};
#ifdef __ANDROID__
    touch::Controls controls_;
    touch::Layout layout_;
    SDL_Rect safeArea_{};
    int pixelWidth_{}, pixelHeight_{};
    float density_{};
    float touchScale_{1};
    bool enlargeSidebar_{true};
    std::deque<KeyEvent> textInput_;
    static bool SDLCALL lifecycle(void*, SDL_Event*);
    void updateLayout();
    void pollTouch();
    void pollTextInput();
#endif
    void S_WaitForSDLEvent();
    void pollKeyboard();
    void pollMouse();
    void openJoystick();
    void closeJoystick();
    void pollJoystick(bool resumed);
};

} // namespace x3::video
