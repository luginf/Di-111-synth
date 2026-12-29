# Di-111 for Akai MPC (prototype)

A port of the Di-111 engine (`web/d110_web_engine.*`: the D-110 firmware core plus munt, no JUCE) to MPC OS
as a VST2 plugin, built with the [open-mpc](https://github.com/open-mpc/mpc-vst-plugins) toolkit.
See issue #16. Status: 0.4.0 adds Buffer and load readout; earlier, 0.3.0 ran on an MPC X (Gen1, dropouts on some patches). 0.2.0 tried by the reporter on an MPC Live 3 (Gen2, MPC OS 3.11.0): sound, instrument
and channel selection, touch and remote screen work, no crackling heard. Gen1 (armv7) has only run under qemu.
The favorites and SysEx loading are newer than that test.

- `engine.cpp`: `mpc_engine()` on top of `d110web::Engine`, run on a thread of its own into a ring kept 768 to 3072 frames
  (17 to 70 ms, "Buffer") ahead; `render()` only copies and counts dropouts (status reads "Load N%, N dropouts"; stderr gets one line per
  5 s when they rise, `D111_RINGLOG=1` always); MIDI goes through a single-producer FIFO; the thread pins itself to
  the fast cores of a big.LITTLE CPU and boots the firmware itself. `D111_NOTHREAD=1` runs inline (deterministic tests).
- The page: the LCD (two text readouts), the instrument selector (`inst`, 1-128, named from
  the ROM; it sends a Program Change on `chan`), MIDI channel, volume, status and the 16 panel buttons (momentary,
  one at a time: no two-button combinations).
- Favorites: `+ FAVORITE` / `- FAVORITE` add or remove the current instrument (marked `*`); MPC's PRESET menu lists
  them (32 slots). One list for all projects and instances, in `d111-roms/favorites.txt`.
- SysEx banks: the `.syx`/`.mid` files of `d111-sysex/` (no subfolder, read at load; see `sysex-README.txt`).
  `BANK` picks the ROM or a file; with a file, the instrument selector lists its tones, written to the Tone Temporary
  area of the Part on the channel. `LOAD FILE` sends the whole file as a dump (status: "Loading, N left"). A dump with
  system settings can move the Parts to other channels; the channel labels and tone target assume the factory map.
- As on the desktop and web versions, the engine emulates the real LA32's partial mixing, which inverts the phase of
  half the partial slots: after some tones, a sound can come out differently (quieter or brighter) for a while.
- MIDI channel: everything received is moved to the selected channel. With the D-110's factory settings Part 1 to 8
  answer on channels 2 to 9 and the rhythm part on 10; nothing listens on 1 and 11 to 16, hence "(none)".
- `vst.json`, `params.json`, `layout.conf`: the toolkit's port description.
- `munt-include/`: the configured munt headers (`config.h` + copies), as CMake generates them.
- ROMs are never shipped: the user puts them in `d111-roms/` next to the plugin, see `roms-README.txt`.
- `package.sh <version>` makes the release zips from the two cross builds.

- Buffer (17, 35, 52, 70 ms): how far ahead the emulator thread runs. A longer one rides out spikes and delays notes by
  as much. Status reads "Load N%" (peak CPU use of the emulator thread, as a share of one core) and the dropouts, both
  since the last change of instrument or buffer. A load near 100% cannot be fixed by a longer buffer. The thread asks
  for SCHED_FIFO 15, below MPC's audio threads, and drops back to normal priority while its load is 95% or more.

A project saves the volume, MIDI channel, buffer, bank and instrument (the plugin's "state" chunk).

Limits: no saved battery RAM (edits made with the panel are lost when the plugin is unloaded), and the instrument
selector does not follow changes made with the panel buttons (the LCD does); the play screen's
activity blocks are not shown.

## Offline test

    git clone https://github.com/open-mpc/mpc-vst-plugins   # outside this repo
    D111_ROMS=<folder with the five files> mpc-vst-plugins/tools/test_port.sh mpc/vst.json

The toolkit's note test plays too early (the firmware needs a few seconds to boot, and it sends on channel 1), so
it prints `warn note 60 -> rms 0.0000` even with the ROMs. `tests/smoke.cpp` is the audio check: it boots for 5 s,
plays note 60 and prints the rms (about 1560 here). Link it with the objects the host test leaves in
`mpc/build/` (see the commands in the commit that added it) and run it with `D111_ROMS` set. Without the ROMs the
engine stays silent and its status reads "Missing ROM: ...".

## Cross build without Docker, test under qemu-user

    mpc/build_cross.sh armv7      # Gen1 MPC and Force  -> mpc/build/armv7/di111.so
    mpc/build_cross.sh aarch64    # Gen2                -> mpc/build/aarch64/di111.so
    mpc/build_cross.sh native     # this PC, no sanitizer, to time the engine

Uses Bootlin's `armv7-eabihf` and `aarch64` glibc toolchains (stable 2024.05, gcc 13.3) and a checkout of the
toolkit; both are looked for in `/media/eric/sauvegardes/claude-tools/` (`CROSS_DIR`, `MPC_TOOLKIT`). The plugin
exports only `VSTPluginMain`; libstdc++ is linked statically. The highest glibc symbol is 2.38 (the device has 2.39 on
MPC OS 3.x; the toolkit's Docker builds aim at 2.31/2.32 so that MPC OS 2.x loads them too: not met here).
`build/<target>/smoke` is the audio test; run it under `qemu-user-static` (extracted from the Ubuntu package, no root):

    D111_ROMS=<roms> qemu-aarch64-static -L <toolchain>/aarch64-buildroot-linux-gnu/sysroot mpc/build/aarch64/smoke

x86, aarch64 and armv7 play the same note at about the same level (rms about 1560). qemu speed says nothing about the device.

## To do

- Measure CPU, dropouts and latency on a real Gen1 and Gen2 (the x86 numbers: 0 dropouts at -O2, first sound 20.5 ms
  after the note-on = 17 ms ring + one block). If the device drops out, read the load and try a longer Buffer.
- Battery RAM as the plugin state chunk; glibc 2.31/2.32 builds so that MPC OS 2.x loads it.
