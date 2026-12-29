// toki-batch for a web page or a worker: one question per call instead of one
// per line. The answers are the same. Built by build-wasm.sh.
#define TOKI_WASM
#include "batch.cpp"
#include <emscripten.h>

namespace {
// Two engines with tables of this size and their work fit into the memory
// build-wasm.sh allows. It is measured, see README.md.
constexpr int MaxWasmHashMiB = 128;

// Needs no memory, unlike the usual answers.
constexpr const char* NoMemory = "{\"id\":null,\"verdict\":\"error\",\"error\":\"out of memory\"}";
constexpr const char* Broken =
    "{\"id\":null,\"verdict\":\"error\",\"error\":\"an earlier question did not return. Start a new module\"}";
}

// The text of the answer, valid until the next call. There is one session for
// each module, so the size of its tables in MiB (0 for 64) is that of the first call.
extern "C" EMSCRIPTEN_KEEPALIVE const char* tsume_ask(const char* question, int hash) {
    // A trap, such as a stack overflow, skips every destructor. After that
    // nothing in this memory can be trusted.
    static bool inside = false;
    if (inside) return Broken;
    inside = true;
    static string out;
    const char* reply = NoMemory;
    try {
        string().swap(out); // the last answer may be large
        if (hash<0 || hash>MaxWasmHashMiB) throw Refused("hash must be 1 to "+to_string(MaxWasmHashMiB)+" MiB here");
        static Session session(hash ? hash : 64);
        Question defaults;
        defaults.need_nodes = true;
        out = answer(session,question,defaults);
        reply = out.c_str();
    } catch (const std::bad_alloc&) {
    } catch (const std::exception& ex) {
        try {
            out = "{\"id\":null,\"verdict\":\"error\",\"error\":"+json::quote(ex.what())+"}";
            reply = out.c_str();
        } catch (const std::bad_alloc&) {}
    }
    inside = false;
    return reply;
}
