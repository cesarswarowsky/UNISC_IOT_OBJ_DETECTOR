#pragma once

#include <stddef.h>

namespace navigation {
enum class Screen { Home, Models, Install, WifiMenu, Detection, Preview, Captured, Error, Wifi };
enum class HomeItem { Models, Wifi, Preview, Count };
enum class Button { Up, Down, Back, Confirm };
enum class Action {
    None, ShowMenu, EndWebPreview, CancelInstall, OpenInstall, ConfigureWifi,
    ChangeWifiConnection, CloseWifi, ShowWifi, StartDetection, StartCameraPreview
};

struct Decision {
    Action action;
    Screen menu;
    Decision(Action effect, Screen destination = Screen::Home) : action(effect), menu(destination) {}
};

class State {
public:
    Screen screen = Screen::Home;
    Screen captureReturn = Screen::Home;
    size_t selectedModel = 0;

    size_t selection(Screen menu) const;
    Decision onButton(Button button, bool webPreviewActive, size_t installIndex);

private:
    size_t selectedHome = 0;
    size_t selectedWifi = 0;
};
}
