// Offline regression tests for the controller navigation primitives currently
// implemented in src/host/ui_controller.h.
#include "../src/host/ui_controller.h"

#include <array>
#include <cstdio>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(condition, message)                                      \
  do {                                                                  \
    if (condition) {                                                    \
      ++g_pass;                                                         \
    } else {                                                            \
      ++g_fail;                                                         \
      std::printf("  FAIL: %s (line %d)\\n", message, __LINE__);       \
    }                                                                   \
  } while (0)

static void test_tool_navigation() {
  using namespace longan;

  // The current root tool grid has two columns; mod lists are vertical.
  for (int count = 1; count <= 10; ++count) {
    for (int i = 0; i < count; ++i) {
      CHECK(tool_neighbor(i, count, true, -1, 0) == (i % 2 ? i - 1 : i),
            "grid left stays in the same row");
      CHECK(tool_neighbor(i, count, true, 1, 0) ==
                (i % 2 == 0 && i + 1 < count ? i + 1 : i),
            "grid right stays in the same row");
      CHECK(tool_neighbor(i, count, true, 0, 1) ==
                (i + 2 < count ? i + 2 : i),
            "grid down keeps the same column");
      CHECK(tool_neighbor(i, count, true, 0, -1) ==
                (i >= 2 ? i - 2 : i),
            "grid up keeps the same column");
      CHECK(tool_neighbor(i, count, false, 1, 0) == i,
            "vertical lists ignore horizontal input");
      CHECK(tool_neighbor(i, count, false, 0, 1) ==
                (i + 1 < count ? i + 1 : i),
            "vertical lists advance one item");
    }
  }
  CHECK(tool_neighbor(0, 0, true, 0, 1) == 0,
        "empty tool list stays at zero");
}

static void test_gamepad_repeater() {
  using namespace longan;
  gamepad_nav_repeater nav;

  auto first = nav.poll(1000, false, true, false, false, 0, 0, 15);
  CHECK(first.down && !first.up && !first.left && !first.right,
        "initial D-pad press responds immediately");
  CHECK(!nav.poll(1359, false, true, false, false, 0, 0, 15).any(),
        "no repeat before initial delay");
  CHECK(nav.poll(1360, false, true, false, false, 0, 0, 15).down,
        "first repeat occurs at 360ms");
  CHECK(!nav.poll(1459, false, true, false, false, 0, 0, 15).any(),
        "repeat waits for 100ms interval");
  CHECK(nav.poll(1460, false, true, false, false, 0, 0, 15).down,
        "steady repeat occurs at 100ms");
  auto changed = nav.poll(1470, false, false, false, true, 0, 0, 15);
  CHECK(changed.right && !changed.down,
        "changing direction responds immediately");
  CHECK(!nav.poll(1600, false, false, false, true, 0, 0, 15).any(),
        "direction change restarts initial delay");
  CHECK(!nav.poll(1610, false, false, false, false, 0, 0, 15).any(),
        "releasing input returns to idle");

  CHECK(!nav.poll(2000, false, false, false, false, 8000, -9000, 15).any(),
        "small stick drift is rejected");
  CHECK(nav.poll(2050, false, false, false, false, 20000, 0, 15).right,
        "strong stick movement engages");
  CHECK(!nav.poll(2100, false, false, false, false, 13000, 0, 15).any(),
        "stick hysteresis prevents chatter");
  CHECK(!nav.poll(2150, false, false, false, false, 5000, 0, 15).any(),
        "stick releases below threshold");

  auto diagonal = nav.poll(2200, false, false, false, false, 22000, 26000, 15);
  CHECK(diagonal.up && !diagonal.down && !diagonal.left && !diagonal.right,
        "diagonal stick input selects only dominant axis");
  auto priority = nav.poll(2250, false, false, true, false, 28000, 28000, 15);
  CHECK(priority.left && !priority.up && !priority.right,
        "D-pad takes priority over analog stick");
}

static void test_launch_failure_modal() {
  using namespace longan;
  launch_failure_modal_nav modal;
  CHECK(!modal.is_open(), "launch failure modal starts closed");

  modal.open(5);
  CHECK(modal.is_open(), "modal opens");
  CHECK(modal.focused() == launch_failure_btn::dismiss,
        "Dismiss is the default focus");
  CHECK(modal.restore_game_index() == 5,
        "modal remembers selected game");
  CHECK(modal.activate() == launch_failure_action::dismiss,
        "A on Dismiss closes modal");
  CHECK(!modal.is_open(), "modal closes after Dismiss");

  modal.open(2);
  CHECK(!modal.move(-1), "focus cannot move before Dismiss");
  CHECK(modal.move(1) && modal.focused() == launch_failure_btn::retry,
        "focus moves to Retry");
  CHECK(modal.activate() == launch_failure_action::retry,
        "A on Retry requests retry");
  CHECK(modal.move(1) && modal.focused() == launch_failure_btn::view_log,
        "focus moves to View log");
  CHECK(!modal.move(1), "focus cannot move past View log");
  CHECK(modal.shortcut_view_log() == launch_failure_action::view_log,
        "log shortcut is available while modal is open");
  CHECK(modal.back() == launch_failure_action::dismiss,
        "B dismisses modal");
  CHECK(!modal.is_open() && modal.restore_game_index() == 2,
        "B closes modal and preserves game selection");
  CHECK(modal.back() == launch_failure_action::none,
        "B on closed modal does nothing");
}

static void test_settings_navigation() {
  using namespace longan;
  std::array<int, k_settings_total_rows> seen{};
  int listed = 0;

  CHECK(k_settings_total_rows == 47,
        "settings row count matches current controller");
  CHECK(k_settings_section_count == 7,
        "settings section count matches current controller");

  for (int section = 0; section < k_settings_section_count; ++section) {
    const auto& definition = k_settings_section_defs[section];
    CHECK(definition.row_count > 0 && definition.row_count <= 16,
          "settings section row count is valid");
    for (int row = 0; row < definition.row_count; ++row) {
      const int id = definition.rows[row];
      CHECK(id >= 0 && id < k_settings_total_rows,
            "settings row id is in range");
      if (id >= 0 && id < k_settings_total_rows) ++seen[id];
      ++listed;
    }
  }

  CHECK(listed == k_settings_total_rows,
        "all current settings rows are listed");
  for (int id = 0; id < k_settings_total_rows; ++id) {
    CHECK(seen[id] == 1,
          "each current settings row appears exactly once");
  }

  settings_nav_state nav;
  nav.set_visible_rows(7);
  for (int section = 0; section < k_settings_section_count; ++section) {
    nav.select_section(section, false);
    CHECK(nav.in_sidebar() && nav.active_section() == section,
          "selected sidebar section is synchronized");
    CHECK(nav.activate() == settings_nav_action::moved && !nav.in_sidebar(),
          "A enters selected settings section");

    const auto& definition = k_settings_section_defs[section];
    for (int row = 0; row < definition.row_count; ++row) {
      CHECK(nav.selected_row_id() == definition.rows[row],
            "D-pad selection follows current section row order");
      CHECK(nav.row_slot() >= nav.scroll_offset() &&
                nav.row_slot() < nav.scroll_offset() + nav.visible_rows(),
            "focused row remains inside visible viewport");
      CHECK(nav.activate() == settings_nav_action::activate_row,
            "A activates focused setting");
      if (row + 1 < definition.row_count) {
        CHECK(nav.step_vertical(1) == settings_nav_action::moved,
              "Down advances to next setting");
      }
    }

    CHECK(nav.back() == settings_nav_action::moved && nav.in_sidebar(),
          "B returns from rows to sidebar");
    CHECK(nav.sidebar_index() == section,
          "B restores the current sidebar section");
  }

  // The sidebar contains seven sections followed by Reset Defaults.
  nav.select_section(0, false);
  for (int i = 0; i < k_settings_section_count; ++i) {
    CHECK(nav.step_vertical(1) == settings_nav_action::moved,
          "Down advances through sidebar entries");
  }
  CHECK(nav.on_reset_button(), "Reset Defaults is reachable");
  CHECK(nav.activate() == settings_nav_action::reset_defaults,
        "A activates Reset Defaults");

  nav.select_section(0, true);
  CHECK(nav.step_horizontal(-1, true) ==
            settings_nav_action::adjust_left,
        "Left adjusts an adjustable setting");
  CHECK(nav.step_horizontal(1, true) ==
            settings_nav_action::adjust_right,
        "Right adjusts an adjustable setting");
  CHECK(nav.step_horizontal(-1, false) == settings_nav_action::moved &&
            nav.in_sidebar(),
        "Left returns to sidebar on a non-adjustable setting");
  CHECK(nav.back() == settings_nav_action::exit_to_home,
        "B from sidebar exits Settings");
}

int main() {
  test_tool_navigation();
  test_gamepad_repeater();
  test_launch_failure_modal();
  test_settings_navigation();
  std::printf("test_ui_controller: %d passed, %d failed\\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
