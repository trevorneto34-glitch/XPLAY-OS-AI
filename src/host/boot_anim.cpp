// XPLAY OS original procedural startup animation.
// Deliberately independent from packaged Tiramisu animation assets.
#include "boot_anim.h"
#include "host_log.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace longan {
namespace {
constexpr unsigned k_width = 960;
constexpr unsigned k_height = 540;
constexpr uint32_t k_fps = 24;
constexpr uint32_t k_frames = 84; // 3.5 seconds

struct anim_state {
  bool active = false;
  uint32_t frame_count = 0;
  uint32_t fps = k_fps;
  ULONGLONG start_ms = 0;
  int64_t decoded_idx = -1;
  std::vector<uint8_t> bgra;
  uint64_t frame_ver = 0;
  unsigned width = k_width;
  unsigned height = k_height;
};

std::mutex g_mu;
anim_state g_anim;

void release_locked() {
  g_anim.active = false;
  g_anim.bgra.clear();
  g_anim.bgra.shrink_to_fit();
  g_anim.decoded_idx = -1;
}

void put_glow_pixel(uint8_t* p, float amount, float r, float g, float b) {
  p[0] = static_cast<uint8_t>(std::min(255.0f, p[0] + b * amount));
  p[1] = static_cast<uint8_t>(std::min(255.0f, p[1] + g * amount));
  p[2] = static_cast<uint8_t>(std::min(255.0f, p[2] + r * amount));
}

void draw_boot_wordmark_locked() {
  static const uint8_t glyphs[7][7] = {
      {17,17,10,4,10,17,17},   // X
      {30,17,17,30,16,16,16},  // P
      {16,16,16,16,16,16,31},  // L
      {14,17,17,31,17,17,17},  // A
      {17,17,10,4,4,4,4},      // Y
      {14,17,17,17,17,17,14},  // O
      {15,16,16,14,1,1,30},    // S
  };
  const char* label = "XPLAY OS";
  constexpr int scale = 4;
  constexpr int advance = 24;
  const int start_x = static_cast<int>((k_width - 8 * advance) / 2);
  const int start_y = 408;
  for (int c = 0; c < 8; ++c) {
    int glyph_index = -1;
    switch (label[c]) {
      case 'X': glyph_index = 0; break;
      case 'P': glyph_index = 1; break;
      case 'L': glyph_index = 2; break;
      case 'A': glyph_index = 3; break;
      case 'Y': glyph_index = 4; break;
      case 'O': glyph_index = 5; break;
      case 'S': glyph_index = 6; break;
      default: break;
    }
    if (glyph_index < 0) continue;
    for (int row = 0; row < 7; ++row) {
      for (int col = 0; col < 5; ++col) {
        if (!(glyphs[glyph_index][row] & (1u << (4 - col)))) continue;
        for (int yy = 0; yy < scale; ++yy) {
          for (int xx = 0; xx < scale; ++xx) {
            const int x = start_x + c * advance + col * scale + xx;
            const int y = start_y + row * scale + yy;
            if (x < 0 || y < 0 || x >= static_cast<int>(k_width) ||
                y >= static_cast<int>(k_height)) continue;
            uint8_t* p = g_anim.bgra.data() +
                (static_cast<size_t>(y) * k_width + static_cast<unsigned>(x)) * 4u;
            put_glow_pixel(p, 0.96f, 226.0f, 218.0f, 255.0f);
          }
        }
      }
    }
  }
}

void render_frame_locked(uint32_t frame) {
  const float t = static_cast<float>(frame) / static_cast<float>(k_fps);
  const float pulse = 0.5f + 0.5f * std::sin(t * 3.6f);
  g_anim.bgra.resize(static_cast<size_t>(k_width) * k_height * 4u);
  for (unsigned y = 0; y < k_height; ++y) {
    const float ny = (static_cast<float>(y) - k_height * 0.5f) / (k_height * 0.5f);
    for (unsigned x = 0; x < k_width; ++x) {
      const float nx = (static_cast<float>(x) - k_width * 0.5f) / (k_width * 0.5f);
      const float radial = std::exp(-(nx * nx * 2.8f + ny * ny * 5.2f));
      const float edge = 1.0f - std::min(1.0f, std::sqrt(nx * nx + ny * ny) * 0.72f);
      const size_t at = (static_cast<size_t>(y) * k_width + x) * 4u;
      uint8_t* p = g_anim.bgra.data() + at;
      p[0] = static_cast<uint8_t>(12.0f + 17.0f * radial + 5.0f * edge);
      p[1] = static_cast<uint8_t>(5.0f + 7.0f * radial);
      p[2] = static_cast<uint8_t>(9.0f + 25.0f * radial);
      p[3] = 255;

      // A luminous violet X monogram, with a soft cyan inner edge.
      const float lx = (static_cast<float>(x) - 480.0f) / 104.0f;
      const float ly = (static_cast<float>(y) - 258.0f) / 104.0f;
      const float d1 = std::fabs(ly - lx);
      const float d2 = std::fabs(ly + lx);
      const bool inside = std::fabs(lx) < 1.0f && std::fabs(ly) < 1.0f;
      if (inside && (d1 < 0.115f || d2 < 0.115f)) {
        const float core = (d1 < 0.045f || d2 < 0.045f) ? 1.0f : 0.55f;
        put_glow_pixel(p, core * (0.78f + pulse * 0.22f),
                       190.0f, 74.0f, 255.0f);
      }
      const float rr = std::sqrt(lx * lx + ly * ly);
      if (std::fabs(rr - 1.24f) < 0.018f)
        put_glow_pixel(p, 0.45f + pulse * 0.25f, 80.0f, 34.0f, 255.0f);
      if (std::fabs(rr - 1.34f) < 0.008f)
        put_glow_pixel(p, 0.25f, 35.0f, 220.0f, 245.0f);
    }
  }

  // Deterministic floating particles: smooth motion, no random allocations.
  for (unsigned i = 0; i < 54; ++i) {
    const float seed = static_cast<float>(i) * 1.61803f;
    const float px = 480.0f + std::sin(seed + t * (0.20f + (i % 5) * 0.035f)) *
                                 (170.0f + (i % 7) * 42.0f);
    const float py = 270.0f + std::cos(seed * 1.37f + t * 0.31f) *
                                 (90.0f + (i % 9) * 24.0f);
    const int radius = 1 + static_cast<int>(i % 3);
    const int cx = static_cast<int>(px), cy = static_cast<int>(py);
    for (int oy = -radius; oy <= radius; ++oy) {
      for (int ox = -radius; ox <= radius; ++ox) {
        if (ox * ox + oy * oy > radius * radius) continue;
        const int x = cx + ox, y = cy + oy;
        if (x < 0 || y < 0 || x >= static_cast<int>(k_width) ||
            y >= static_cast<int>(k_height)) continue;
        uint8_t* p = g_anim.bgra.data() +
            (static_cast<size_t>(y) * k_width + static_cast<unsigned>(x)) * 4u;
        put_glow_pixel(p, 0.42f, 155.0f, 75.0f, 255.0f);
      }
    }
  }
  draw_boot_wordmark_locked();
  g_anim.decoded_idx = frame;
  ++g_anim.frame_ver;
}
} // namespace

bool boot_anim_start(const std::string& unused_legacy_path) {
  (void)unused_legacy_path;
  std::lock_guard<std::mutex> lk(g_mu);
  g_anim.active = true;
  g_anim.fps = k_fps;
  g_anim.frame_count = k_frames;
  g_anim.start_ms = GetTickCount64();
  g_anim.decoded_idx = -1;
  g_anim.frame_ver = 0;
  render_frame_locked(0);
  log_line("XPLAY OS: original cinematic startup sequence started");
  return true;
}

bool boot_anim_is_active() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_anim.active;
}

void boot_anim_skip() {
  std::lock_guard<std::mutex> lk(g_mu);
  if (!g_anim.active) return;
  release_locked();
  log_line("XPLAY OS: startup sequence skipped");
}

bool boot_anim_get_frame(uint64_t uploaded_frame_id,
                         std::vector<uint8_t>* out_bgra, unsigned* out_w,
                         unsigned* out_h, uint64_t* out_frame_id,
                         float* out_opacity) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (!g_anim.active) return false;
  const double elapsed = static_cast<double>(GetTickCount64() - g_anim.start_ms) * 0.001;
  const double total = static_cast<double>(g_anim.frame_count) / g_anim.fps;
  if (elapsed >= total + 0.05) {
    release_locked();
    return false;
  }
  uint32_t idx = static_cast<uint32_t>(elapsed * g_anim.fps);
  if (idx >= g_anim.frame_count) idx = g_anim.frame_count - 1;
  if (static_cast<int64_t>(idx) != g_anim.decoded_idx) render_frame_locked(idx);
  const double remain = total - elapsed;
  const float opacity = remain < 0.45
      ? static_cast<float>(std::clamp(remain / 0.45, 0.0, 1.0)) : 1.0f;
  if (out_opacity) *out_opacity = opacity;
  if (out_w) *out_w = k_width;
  if (out_h) *out_h = k_height;
  if (out_frame_id) *out_frame_id = g_anim.frame_ver;
  if (out_bgra && uploaded_frame_id != g_anim.frame_ver) *out_bgra = g_anim.bgra;
  return true;
}
} // namespace longan
