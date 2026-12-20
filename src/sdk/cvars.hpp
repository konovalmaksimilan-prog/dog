#pragma once

#include <cstddef>

namespace cvars {

// Looks up VEngineCvar007 (tier0.dll). Failure is non-fatal: every getter falls back to the stock CS2 default.
bool init();

float get_float(const char* name, float fallback);
bool get_bool(const char* name, bool fallback);
int get_int(const char* name, int fallback); // an integer convar (mp_forcecamera)
// A string convar's text ("name"): false when it is not there or does not read as text.
bool get_string(const char* name, char* out, size_t cap);
// Writes the value (the camera options and removals). False when the convar is not there.
bool set_float(const char* name, float value);
bool set_bool(const char* name, bool value);

} // namespace cvars
