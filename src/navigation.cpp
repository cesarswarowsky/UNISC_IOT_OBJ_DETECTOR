#include "navigation.h"

namespace navigation {
namespace {
constexpr auto HomeCount = static_cast<size_t>(HomeItem::Count);

size_t moveSelection(size_t index, size_t count, Button button) {
    return (index + (button == Button::Up ? count - 1 : 1)) % count;
}
}

size_t State::selection(Screen menu) const {
    if (menu == Screen::Home) return selectedHome;
    if (menu == Screen::WifiMenu) return selectedWifi;
    return selectedModel;
}

Decision State::onButton(Button button, bool webPreviewActive, size_t installIndex) {
    const bool back = button == Button::Back;
    if (webPreviewActive && screen != Screen::Install) {
        return {back ? Action::EndWebPreview : Action::None};
    }
    const bool move = button == Button::Up || button == Button::Down;
    switch (screen) {
    case Screen::Home:
        if (move) {
            selectedHome = moveSelection(selectedHome, HomeCount, button);
            return {Action::ShowMenu, Screen::Home};
        }
        if (back) return {Action::None};
        switch (static_cast<HomeItem>(selectedHome)) {
        case HomeItem::Models: return {Action::ShowMenu, Screen::Models};
        case HomeItem::Wifi:
            selectedWifi = 0;
            return {Action::ShowMenu, Screen::WifiMenu};
        case HomeItem::Preview: return {Action::StartCameraPreview};
        case HomeItem::Count: return {Action::None};
        }
        return {Action::None};
    case Screen::Models:
        if (move) {
            selectedModel = moveSelection(selectedModel, installIndex + 1, button);
            return {Action::ShowMenu, Screen::Models};
        }
        if (back) return {Action::ShowMenu, Screen::Home};
        return {selectedModel == installIndex ? Action::OpenInstall : Action::StartDetection};
    case Screen::WifiMenu:
        if (move) {
            selectedWifi = 1 - selectedWifi;
            return {Action::ShowMenu, Screen::WifiMenu};
        }
        if (back) return {Action::ShowMenu, Screen::Home};
        return {selectedWifi == 0 ? Action::ConfigureWifi : Action::ChangeWifiConnection};
    case Screen::Wifi:
        return {back ? Action::CloseWifi : Action::None};
    case Screen::Detection:
        return {back ? Action::ShowMenu : Action::None, Screen::Models};
    case Screen::Captured:
        if (!back) return {Action::None};
        if (captureReturn == Screen::Wifi) return {Action::ShowWifi};
        return {Action::ShowMenu, captureReturn};
    case Screen::Preview:
    case Screen::Error:
        return {back ? Action::ShowMenu : Action::None, Screen::Home};
    case Screen::Install:
        return {back ? Action::CancelInstall : Action::None};
    }
    return {Action::None};
}
}
