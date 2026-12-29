// toki-batch for a web page or a worker: one question per call instead of one
// per line. The answers are the same. Built by build-wasm.sh.
#define TOKI_WASM
#include "batch.cpp"
#include <emscripten.h>

// The text of the answer, valid until the next call. There is one session for
// each module, so the size of its tables in MiB is that of the first call.
extern "C" EMSCRIPTEN_KEEPALIVE const char* tsume_ask(const char* question, int hash) {
    static string out;
    try {
        static Session session(hash>=1 && hash<=MaxHashMiB ? hash : 64);
        out = answer(session,question,{});
    } catch (const std::exception& ex) {
        out = "{\"id\":null,\"verdict\":\"error\",\"error\":"+json::quote(ex.what())+"}";
    }
    return out.c_str();
}
