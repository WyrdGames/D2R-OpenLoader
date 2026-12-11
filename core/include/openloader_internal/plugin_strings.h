// Plugin string files, handed from the host to the compat string store.
#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {

// One active strings resource of one plugin; every pointer is borrowed for the duration of the call.
struct ol_plugin_string_source {
	const char* nameSpace; // the plugin's string namespace; empty when its id gives none
	const char* path;      // its virtual data/local/lng/strings/ path, for diagnostics
	const char* json;      // not NUL-terminated
	size_t      jsonSize;
};

// Replaces the whole plugin set (count 0 clears it). Zero rejects the new set and keeps the previous one.
typedef int32_t (*ol_set_plugin_string_sources_fn)(const ol_plugin_string_source* sources, size_t count);

}
