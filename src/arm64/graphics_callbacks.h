#pragma once

#include <string>

namespace elixir::arm64 {
class Machine;
struct Gate;
struct CallFrame;
bool GraphicsCall(Machine& machine, const Gate& gate, CallFrame& frame, std::string& error);
}
