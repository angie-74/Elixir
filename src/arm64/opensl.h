#pragma once

#include <string>

namespace elixir::arm64 {
class Machine;
struct Gate;
struct CallFrame;

void ReleaseOpenSl(Machine& runtime);
bool OpenSl(Machine& runtime, const Gate& gate, CallFrame& frame, std::string& error);
}
