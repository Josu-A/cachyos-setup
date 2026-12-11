#include "ui.hpp"

#include <format>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <memory>

namespace cs::ui {

using namespace ftxui;

namespace {

Element help(const std::string& keys) { return text(keys) | dim; }

// q / Esc aborts, c continues.
Component with_keys(Component c, ScreenInteractive& screen, bool& accepted) {
  return CatchEvent(std::move(c), [&](const Event& e) {
    if (e == Event::Character('q') || e == Event::Escape) {
      accepted = false;
      screen.Exit();
      return true;
    }
    if (e == Event::Character('c')) {
      accepted = true;
      screen.Exit();
      return true;
    }
    return false;
  });
}

}  // namespace

std::optional<StrSet> choose_groups(const std::vector<GroupChoice>& groups, const StrSet& preselected,
                                    const std::string& hardware) {
  auto screen = ScreenInteractive::Fullscreen();
  auto checked = std::make_unique<bool[]>(groups.size());
  auto list = Container::Vertical({});
  for (size_t i = 0; i < groups.size(); ++i) {
    const auto& g = groups[i];
    checked[i] = g.required || preselected.contains(g.name);
    auto opt = CheckboxOption::Simple();
    opt.label = g.required ? g.name + " (required)" : g.name;
    opt.checked = &checked[i];
    if (g.required) opt.on_change = [&checked, i] { checked[i] = true; };
    list->Add(Checkbox(opt));
  }

  bool accepted = false;
  auto buttons = Container::Horizontal({
      Button(" Continue ", [&] { accepted = true; screen.Exit(); }, ButtonOption::Border()),
      Button(" Abort ", [&] { accepted = false; screen.Exit(); }, ButtonOption::Border()),
  });
  auto root = Container::Vertical({list, buttons});

  auto view = Renderer(root, [&] {
    Elements rows;
    for (size_t i = 0; i < groups.size(); ++i) {
      const auto& g = groups[i];
      rows.push_back(hbox({
          list->ChildAt(i)->Render() | size(WIDTH, EQUAL, 26),
          text(std::format("{:>4} pkgs  ", g.packages)) | dim,
          text(g.description) | flex,
          text(g.note.empty() ? "" : "  " + g.note) | color(Color::Cyan),
      }));
    }
    return vbox({
               text("cachyos-setup — choose groups for this machine") | bold,
               text(hardware) | dim,
               separator(),
               vbox(std::move(rows)) | vscroll_indicator | yframe | flex,
               separator(),
               buttons->Render(),
               help("↑/↓ move · space/enter toggle · tab buttons · c continue · q abort"),
           }) |
           border;
  });

  screen.Loop(with_keys(view, screen, accepted));
  if (!accepted) return std::nullopt;
  StrSet out;
  for (size_t i = 0; i < groups.size(); ++i)
    if (checked[i]) out.insert(groups[i].name);
  return out;
}

std::optional<StrSet> choose_excludes(const std::vector<Section>& sections, const StrSet& excluded) {
  auto screen = ScreenInteractive::Fullscreen();

  struct Row {
    size_t section;
    std::string package;
  };
  std::vector<Row> rows;
  for (size_t s = 0; s < sections.size(); ++s)
    for (const auto& p : sections[s].packages) rows.push_back({s, p});

  auto checked = std::make_unique<bool[]>(rows.size());
  auto list = Container::Vertical({});
  for (size_t i = 0; i < rows.size(); ++i) {
    checked[i] = !excluded.contains(rows[i].package);
    auto opt = CheckboxOption::Simple();
    opt.label = rows[i].package;
    opt.checked = &checked[i];
    list->Add(Checkbox(opt));
  }

  bool accepted = false;
  auto buttons = Container::Horizontal({
      Button(" Install ", [&] { accepted = true; screen.Exit(); }, ButtonOption::Border()),
      Button(" Abort ", [&] { accepted = false; screen.Exit(); }, ButtonOption::Border()),
  });
  auto root = Container::Vertical({list, buttons});

  auto view = Renderer(root, [&] {
    Elements items;
    size_t unticked = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
      if (i == 0 || rows[i].section != rows[i - 1].section)
        items.push_back(text(" " + sections[rows[i].section].title) | bold | color(Color::Blue));
      items.push_back(hbox({text("   "), list->ChildAt(i)->Render()}));
      if (!checked[i]) ++unticked;
    }
    return vbox({
               text("cachyos-setup — packages to install") | bold,
               text(std::format("{} packages, {} unticked", rows.size(), unticked)) | dim,
               separator(),
               vbox(std::move(items)) | vscroll_indicator | yframe | flex,
               separator(),
               buttons->Render(),
               help("↑/↓ move · space/enter toggle · tab buttons · c install · q abort"),
           }) |
           border;
  });

  screen.Loop(with_keys(view, screen, accepted));
  if (!accepted) return std::nullopt;
  StrSet out;
  for (size_t i = 0; i < rows.size(); ++i)
    if (!checked[i]) out.insert(rows[i].package);
  return out;
}

std::optional<size_t> choose_one(const std::string& title, const std::string& subtitle, const Strings& options) {
  auto screen = ScreenInteractive::FitComponent();
  int selected = 0;
  bool accepted = false;
  MenuOption opt = MenuOption::Vertical();
  opt.on_enter = [&] {
    accepted = true;
    screen.Exit();
  };
  auto menu = Menu(&options, &selected, opt);
  auto view = Renderer(menu, [&] {
    return vbox({
               text(title) | bold,
               text(subtitle) | dim,
               separator(),
               menu->Render() | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 20),
               separator(),
               help("↑/↓ move · enter choose · q stop reviewing"),
           }) |
           border;
  });
  auto keyed = CatchEvent(view, [&](const Event& e) {
    if (e == Event::Character('q') || e == Event::Escape) {
      accepted = false;
      screen.Exit();
      return true;
    }
    return false;
  });
  screen.Loop(keyed);
  if (!accepted) return std::nullopt;
  return static_cast<size_t>(selected);
}

}  // namespace cs::ui
