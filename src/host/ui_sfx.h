// XPLAY OS arcade-style procedural UI audio.
#ifndef XPLAY_OS_HOST_UI_SFX_H
#define XPLAY_OS_HOST_UI_SFX_H

#include "audio.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace longan {
namespace ui_sfx_detail {
constexpr uint32_t k_rate = 48000u;
constexpr double k_tau = 6.28318530717958647692;

inline uint64_t next_voice_id() {
  static std::atomic<uint64_t> seq{0x58504C4159534658ULL};
  return 0x58504C4159534600ULL + (seq.fetch_add(1) % 8u);
}

inline void emit_tone(double dur_sec, double f0, double f1, double f2_ratio,
                      double attack_sec, double decay_exp, float vol) {
  const uint32_t frames = std::max(64u, static_cast<uint32_t>(dur_sec * k_rate));
  std::vector<int16_t> pcm(static_cast<size_t>(frames) * 2u);
  double p1 = 0.0, p2 = 0.0;
  for (uint32_t i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / k_rate;
    const double u = static_cast<double>(i) / frames;
    const double freq = f0 + (f1 - f0) * (1.0 - (1.0 - u) * (1.0 - u));
    p1 += k_tau * freq / k_rate;
    p2 += k_tau * (freq * f2_ratio) / k_rate;
    const double attack = (attack_sec > 0.0 && t < attack_sec) ? t / attack_sec : 1.0;
    const double env = attack * std::exp(-decay_exp * u) * (1.0 - u * u * u);
    const double signal = (0.68 * std::sin(p1) + 0.22 * std::sin(p2) +
                           0.10 * std::sin(p1 * 0.5)) * env;
    const int16_t sample = static_cast<int16_t>(
        std::clamp(signal * 32767.0, -32767.0, 32767.0));
    pcm[static_cast<size_t>(i) * 2u] = sample;
    pcm[static_cast<size_t>(i) * 2u + 1u] = sample;
  }
  audio_play_pcm_chunk(next_voice_id(), pcm.data(),
      static_cast<uint32_t>(pcm.size() * sizeof(int16_t)), k_rate, 2u, 2u, vol);
}

inline void emit_chord(double dur_sec, double fa, double fb, double fc, float vol) {
  const uint32_t frames = std::max(64u, static_cast<uint32_t>(dur_sec * k_rate));
  std::vector<int16_t> pcm(static_cast<size_t>(frames) * 2u);
  for (uint32_t i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / k_rate;
    const double u = static_cast<double>(i) / frames;
    const double env = std::min(1.0, t / 0.009) * std::exp(-3.8 * u) * (1.0 - u * u);
    const double sweep = 1.0 + 0.012 * (1.0 - u);
    const double left = (0.44 * std::sin(k_tau * fa * sweep * t) +
                         0.34 * std::sin(k_tau * fb * t) +
                         0.22 * std::sin(k_tau * fc * t)) * env;
    const double right = (0.44 * std::sin(k_tau * fa * 1.0015 * t) +
                          0.34 * std::sin(k_tau * fb * 0.9985 * t) +
                          0.22 * std::sin(k_tau * fc * t)) * env;
    pcm[static_cast<size_t>(i) * 2u] = static_cast<int16_t>(
        std::clamp(left * 32767.0, -32767.0, 32767.0));
    pcm[static_cast<size_t>(i) * 2u + 1u] = static_cast<int16_t>(
        std::clamp(right * 32767.0, -32767.0, 32767.0));
  }
  audio_play_pcm_chunk(next_voice_id(), pcm.data(),
      static_cast<uint32_t>(pcm.size() * sizeof(int16_t)), k_rate, 2u, 2u, vol);
}
} // namespace ui_sfx_detail

inline void ui_sfx_move()    { ui_sfx_detail::emit_tone(0.042, 1040, 1680, 2.1, 0.001, 8.5, 0.58f); }
inline void ui_sfx_tab()     { ui_sfx_detail::emit_chord(0.115, 440, 660, 990, 0.64f); }
inline void ui_sfx_open()    { ui_sfx_detail::emit_tone(0.145, 360, 920, 1.5, 0.004, 4.6, 0.62f); }
inline void ui_sfx_confirm() { ui_sfx_detail::emit_chord(0.185, 523.25, 783.99, 1567.98, 0.70f); }
inline void ui_sfx_back()    { ui_sfx_detail::emit_tone(0.105, 690, 245, 1.6, 0.003, 5.0, 0.56f); }
inline void ui_sfx_close()   { ui_sfx_detail::emit_tone(0.120, 720, 310, 0.75, 0.003, 5.4, 0.56f); }
inline void ui_sfx_launch()  { ui_sfx_detail::emit_chord(0.420, 130.81, 196.00, 392.00, 0.72f); }
inline void ui_sfx_stage()   { ui_sfx_detail::emit_tone(0.115, 660, 1180, 2.0, 0.003, 6.0, 0.58f); }
inline void ui_sfx_error()   { ui_sfx_detail::emit_tone(0.260, 310, 105, 1.5, 0.003, 3.2, 0.62f); }
inline void ui_sfx_delete()  { ui_sfx_detail::emit_tone(0.145, 380, 185, 1.5, 0.004, 4.8, 0.58f); }
} // namespace longan

#endif // XPLAY_OS_HOST_UI_SFX_H
