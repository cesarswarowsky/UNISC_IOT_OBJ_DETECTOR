#include "navigation.h"

using namespace navigation;

int main() {
    State state;
    constexpr size_t installIndex = 3;

    const auto models = state.onButton(Button::Confirm, false, installIndex);
    if (models.action != Action::ShowMenu || models.menu != Screen::Models) return 1;

    state.screen = Screen::Models;
    const auto wrap = state.onButton(Button::Up, false, installIndex);
    if (wrap.action != Action::ShowMenu || state.selection(Screen::Models) != installIndex) return 2;
    if (state.onButton(Button::Confirm, false, installIndex).action != Action::OpenInstall) return 3;
    state.onButton(Button::Down, false, installIndex);
    if (state.onButton(Button::Confirm, false, installIndex).action != Action::StartDetection) return 4;

    state.screen = Screen::Install;
    if (state.onButton(Button::Back, true, installIndex).action != Action::CancelInstall) return 5;
    if (state.onButton(Button::Confirm, false, installIndex).action != Action::None) return 6;

    state.screen = Screen::Home;
    if (state.onButton(Button::Confirm, true, installIndex).action != Action::None) return 7;
    if (state.onButton(Button::Back, true, installIndex).action != Action::EndWebPreview) return 8;
    state.onButton(Button::Down, false, installIndex);
    const auto wifi = state.onButton(Button::Confirm, false, installIndex);
    if (wifi.action != Action::ShowMenu || wifi.menu != Screen::WifiMenu) return 9;

    state.screen = Screen::WifiMenu;
    if (state.onButton(Button::Confirm, false, installIndex).action != Action::ConfigureWifi) return 10;
    state.onButton(Button::Down, false, installIndex);
    if (state.onButton(Button::Confirm, false, installIndex).action != Action::ChangeWifiConnection) return 11;

    state.screen = Screen::Captured;
    state.captureReturn = Screen::Wifi;
    if (state.onButton(Button::Back, false, installIndex).action != Action::ShowWifi) return 12;
    state.captureReturn = Screen::Models;
    const auto captured = state.onButton(Button::Back, false, installIndex);
    if (captured.action != Action::ShowMenu || captured.menu != Screen::Models) return 13;
}
