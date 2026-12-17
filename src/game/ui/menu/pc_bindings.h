#pragma once
#include "game/settings/pad_layout.h"
#include "launcher/key_bindings.h"
#include "launcher/pad_bindings.h"

namespace disruptor::menu {
enum class Binding { none, action, pad, pick, save, load };
struct Bindings {
    launcher::KeyBindings keys{std::filesystem::path{}};
    launcher::PadBindings pad{std::filesystem::path{}};
    settings::PickKeys picks{};
    settings::MenuPad navigation;
    void read_navigation();
    void read();
    std::string label(Binding type, int index, int column, settings::PadFamily family) const;
    std::string conflict(Binding type, int index, int column, const std::string &name) const;
    bool profile_exists(int index) const { return exists[index - 1]; }
    std::string assign(Binding type, int index, int column, const std::string &name);
    std::string profile(Binding type, int slot);
    std::string reset(int tab);
    bool exists[2]{};

  private:
    bool modern = false;
    bool partial = false;
    const char *failure() const;
    bool store(const launcher::KeyBindings &next, const settings::PickKeys &next_picks);
    bool store_pad(const launcher::PadBindings &next);
};
std::string pad_label(std::string_view source, settings::PadFamily family);
}  // namespace disruptor::menu
