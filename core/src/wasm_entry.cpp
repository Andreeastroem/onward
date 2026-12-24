// Entry translation unit for the Emscripten docs build. The exported symbols live in
// onward_c.cpp inside the static library; referencing one here keeps the linker from
// dropping that object file.
#include "onward/onward_c.h"

extern "C" const char* onward_wasm_keepalive() { return onward_version(); }
