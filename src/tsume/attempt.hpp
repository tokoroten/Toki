#pragma once

#include "../engine.hpp"
#include <new>
#include <string>
#include <string_view>

namespace tsume {
// The reasons for which the engine may give up without a contradiction.
inline bool resource(std::string_view reason) {
    for (std::string_view r : {"nodes","depth","proof size","proof memory","wide tree","wide region","node cap"})
        if (reason==r) return true;
    return false;
}

// The rules of a question, or of a part of it, end with it.
struct KeepSwitches {
    RuleSwitches before = switches;
    ~KeepSwitches() {
        const auto used = switches.recaptures; // a count over the whole question
        switches = before;
        switches.recaptures = used;
    }
};

// Run one stage. A lack of resources is the stage's answer. A
// contradiction inside the engine passes on to Session::ask.
template<class Stage>
std::string attempt(Stage&& stage) {
    try {
        stage();
        return {};
    } catch (search::Stop stop) {
        if (!resource(stop.reason)) throw;
        return stop.reason;
    } catch (const std::bad_alloc&) {
        return "memory";
    }
}
}  // namespace tsume
