// Audio check for the MPC port: boots the firmware, plays note 60 on the plugin's channel and prints the rms.
// The host calls render() every 2.9 ms, so this does too (paced) unless D111_NOTHREAD=1 (inline, as fast as it can).
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
extern "C" {
#include "engine.h"
}
int main(int argc, char **argv) {
  const double bootSec = argc > 1 ? atof(argv[1]) : 5.0, noteSec = argc > 2 ? atof(argv[2]) : 2.0;
  const bool inl = getenv("D111_NOTHREAD") && getenv("D111_NOTHREAD")[0] == '1';
  const mpc_engine_t *e = mpc_engine();
  void *p = e->create(nullptr);
  char b[128];
  std::vector<int16_t> o(256);
  using clk = std::chrono::steady_clock;
  auto next = clk::now();
  auto block = [&]() {
    e->render(p, o.data(), 128);
    if (!inl) { next += std::chrono::microseconds(2902); std::this_thread::sleep_until(next); }
  };
  const auto t0 = clk::now();
  for (int i = 0; i < int(44100 * bootSec / 128); i++) block();
  e->get_param(p, "status", b, sizeof b); printf("status after boot: %s\n", b);
  uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
  e->midi(p, on, 3);
  double rms = 0; int n = 0, peak = 0, firstSound = -1;
  for (int i = 0; i < int(44100 * noteSec / 128); i++) {
    block();
    for (int k = 0; k < 256; k++) { rms += double(o[k]) * o[k]; n++; if (abs(o[k]) > peak) peak = abs(o[k]); if (firstSound < 0 && o[k]) firstSound = i * 128 + k / 2; }
  }
  e->midi(p, off, 3);
  const double s = std::chrono::duration<double>(clk::now() - t0).count();
  e->get_param(p, "status", b, sizeof b);
  printf("note 60: rms %.1f peak %d, first non-zero frame %d after the note-on (%.1f ms), %s, %.1f s wall\n",
         std::sqrt(rms / n), peak, firstSound, firstSound * 1000.0 / 44100, b, s);
  e->destroy(p);
}
