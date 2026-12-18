// C API of the browser build (compiled by Emscripten, driven from JavaScript: the AudioWorklet
// calls d110_render() once per 128-frame quantum). Memory is handed over through malloc()'d
// buffers the JavaScript side fills in; nothing here touches a file system.
#include "d110_web_engine.h"

#include <cstring>
#include <memory>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define D110_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define D110_EXPORT extern "C"
#endif

namespace {
struct Handle {
	d110web::Engine engine;
	d110web::Engine::Roms roms;
	std::vector<uint8_t> rams, memcs;
	std::string error;
};

std::vector<uint8_t> *slot(Handle *h, int kind) {
	switch (kind) {
		case 0: return &h->roms.firmware;
		case 1: return &h->roms.presets;
		case 2: return &h->roms.cgrom;
		case 3: return &h->roms.control;
		case 4: return &h->roms.pcm;
		case 5: return &h->roms.boss;
		case 6: return &h->rams;
		case 7: return &h->memcs;
	}
	return nullptr;
}
} // namespace

D110_EXPORT void *d110_create() { return new Handle(); }
D110_EXPORT void d110_destroy(void *h) { delete static_cast<Handle *>(h); }

// kind: 0 firmware (ic19, 32 KB), 1 presets (ic12, 128 KB), 2 character ROM (4 KB),
// 3 control ROM image, 4 PCM ROM image, 5 BOSS reverb ROM (optional), 6 battery RAM (32 KB,
// optional), 7 memory card (32 KB, optional).
D110_EXPORT void d110_set_data(void *h, int kind, const uint8_t *bytes, int len) {
	if (auto *v = slot(static_cast<Handle *>(h), kind)) v->assign(bytes, bytes + len);
}

D110_EXPORT int d110_start(void *h, double sampleRate) {
	auto *p = static_cast<Handle *>(h);
	if (p->engine.start(std::move(p->roms), sampleRate, std::move(p->rams), std::move(p->memcs))) return 1;
	p->error = p->engine.lastError();
	return 0;
}
D110_EXPORT const char *d110_error(void *h) { return static_cast<Handle *>(h)->error.c_str(); }

D110_EXPORT void d110_midi(void *h, const uint8_t *bytes, int len) { static_cast<Handle *>(h)->engine.midi(bytes, len); }
D110_EXPORT void d110_render(void *h, float *left, float *right, int frames) {
	static_cast<Handle *>(h)->engine.render(left, right, frames);
}

// Front panel. Button indexes are D110CoreNative::setButton()'s; the LCD is what getLcd() returns.
D110_EXPORT void d110_button(void *h, int index, int down) { static_cast<Handle *>(h)->engine.core().setButton(index, down != 0); }
D110_EXPORT int d110_lcd(void *h, uint8_t *out) { return static_cast<Handle *>(h)->engine.core().getLcd(out) ? 1 : 0; }
D110_EXPORT int d110_midi_lamp(void *h) { return static_cast<Handle *>(h)->engine.core().midiLampOn() ? 1 : 0; }

// Battery RAM (32 KB) for persistence (IndexedDB on the JavaScript side).
D110_EXPORT int d110_get_ram(void *h, uint8_t *out) { return static_cast<Handle *>(h)->engine.core().getRam(out) ? 1 : 0; }
