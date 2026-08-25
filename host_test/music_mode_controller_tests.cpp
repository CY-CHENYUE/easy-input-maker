#include <cassert>
#include <cstdint>

#include "music_player/music_mode_controller.h"
#include "keyboard/keymap.h"

namespace {

void double_click_enters_music_mode() {
  easy_input::MusicModeController mc;
  assert(!mc.active());
  assert(mc.state() == easy_input::MusicModeState::Inactive);

  bool changed = mc.handle_encoder_double_click(0);
  assert(changed);
  assert(mc.active());
  assert(mc.state() == easy_input::MusicModeState::Playing);
  assert(mc.volume_percent() == easy_input::MusicModeController::kDefaultVolumePercent);
  assert(mc.current_song_index() == 0);
}

void double_click_exits_music_mode() {
  easy_input::MusicModeController mc;
  mc.handle_encoder_double_click(0);
  assert(mc.active());

  bool changed = mc.handle_encoder_double_click(1000);
  assert(changed);
  assert(!mc.active());
  assert(mc.state() == easy_input::MusicModeState::Inactive);
}

void single_click_pauses_and_resumes() {
  easy_input::MusicModeController mc;
  mc.handle_encoder_double_click(0);
  assert(mc.is_playing());

  bool changed = mc.handle_encoder_click(100);
  assert(changed);
  assert(mc.is_paused());

  changed = mc.handle_encoder_click(200);
  assert(changed);
  assert(mc.is_playing());
}

void single_click_noop_when_inactive() {
  easy_input::MusicModeController mc;
  bool changed = mc.handle_encoder_click(0);
  assert(!changed);
  assert(!mc.active());
}

void encoder_step_adjusts_volume_by_5() {
  easy_input::MusicModeController mc;
  mc.handle_encoder_double_click(0);
  assert(mc.volume_percent() == easy_input::MusicModeController::kDefaultVolumePercent);

  // Right (+1) = +5%
  mc.handle_encoder_step(1);
  assert(mc.volume_percent() == 75);
  mc.handle_encoder_step(1);
  assert(mc.volume_percent() == 80);

  // Left (-1) = -5%
  mc.handle_encoder_step(-1);
  assert(mc.volume_percent() == 75);
}

void volume_clamps_at_0_and_100() {
  easy_input::MusicModeController mc;
  mc.handle_encoder_double_click(0);

  // Clamp at 100
  for (int i = 0; i < 50; ++i) {
    mc.handle_encoder_step(1);
  }
  assert(mc.volume_percent() == 100);

  // Clamp at 0
  for (int i = 0; i < 50; ++i) {
    mc.handle_encoder_step(-1);
  }
  assert(mc.volume_percent() == 0);
}

void encoder_step_noop_when_inactive() {
  easy_input::MusicModeController mc;
  auto vol = mc.handle_encoder_step(1);
  assert(vol == easy_input::MusicModeController::kDefaultVolumePercent);
}

void key_press_advances_song() {
  easy_input::MusicModeController mc;
  mc.set_song_count(3);
  mc.handle_encoder_double_click(0);
  assert(mc.current_song_index() == 0);

  mc.handle_key_press(ai_keyboard::InputId::Key1);
  assert(mc.current_song_index() == 1);
  assert(mc.is_playing());

  mc.handle_key_press(ai_keyboard::InputId::Key3);
  assert(mc.current_song_index() == 2);

  // Wrap around
  mc.handle_key_press(ai_keyboard::InputId::Key8);
  assert(mc.current_song_index() == 0);
}

void key_press_resumes_from_paused() {
  easy_input::MusicModeController mc;
  mc.set_song_count(3);
  mc.handle_encoder_double_click(0);
  mc.handle_encoder_click(100);  // Pause
  assert(mc.is_paused());

  mc.handle_key_press(ai_keyboard::InputId::Key1);
  assert(mc.is_playing());
  assert(mc.current_song_index() == 1);
}

void key_press_noop_when_inactive() {
  easy_input::MusicModeController mc;
  mc.set_song_count(3);
  auto idx = mc.handle_key_press(ai_keyboard::InputId::Key1);
  assert(idx == static_cast<std::size_t>(-1));
}

void re_enter_resets_volume_and_song() {
  easy_input::MusicModeController mc;
  mc.set_song_count(3);
  mc.handle_encoder_double_click(0);
  mc.handle_encoder_step(1);
  mc.handle_encoder_step(1);
  mc.handle_key_press(ai_keyboard::InputId::Key1);
  assert(mc.volume_percent() == 80);
  assert(mc.current_song_index() == 1);

  // Exit and re-enter
  mc.handle_encoder_double_click(1000);
  mc.handle_encoder_double_click(2000);
  assert(mc.volume_percent() == easy_input::MusicModeController::kDefaultVolumePercent);
  assert(mc.current_song_index() == 0);
}

}  // namespace

int main() {
  double_click_enters_music_mode();
  double_click_exits_music_mode();
  single_click_pauses_and_resumes();
  single_click_noop_when_inactive();
  encoder_step_adjusts_volume_by_5();
  volume_clamps_at_0_and_100();
  encoder_step_noop_when_inactive();
  key_press_advances_song();
  key_press_resumes_from_paused();
  key_press_noop_when_inactive();
  re_enter_resets_volume_and_song();
  return 0;
}
