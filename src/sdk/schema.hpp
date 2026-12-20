#pragma once

namespace schema {

// Cross-checks every generated netvar offset against the game's own schema tables (read straight from client.dll's
// static class bindings, no vtable calls) and overrides any that differ. Safe to call once after client.dll loaded.
// Returns the number of offsets that were corrected.
int validate();

// Looks one field up (declaring class + field name). Returns -1 when the scan can't find it.
int find_offset(const char* class_name, const char* field_name);

} // namespace schema
