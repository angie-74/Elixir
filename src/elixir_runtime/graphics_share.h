// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_GRAPHICS_SHARE_H_
#define ELIXIR_RUNTIME_GRAPHICS_SHARE_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace elixir::runtime {

struct GraphicsEngineUse {
  std::uint32_t process_id = 0;
  std::string card;
  std::string engine;
  double percent = 0.0;
};

struct GraphicsProgramUse {
  std::string name;
  double percent = 0.0;
};

struct GraphicsShare {
  bool known = false;
  double own = 0.0;
  double others = 0.0;
  std::vector<GraphicsProgramUse> largest;
};

inline constexpr double kGraphicsShareNamedFrom = 5.0;
inline constexpr std::size_t kGraphicsShareMostNames = 3;
inline constexpr std::size_t kGraphicsShareNameLength = 40;
inline constexpr std::size_t kGraphicsSharesKept = 64;

bool ParseGraphicsEngineInstance(const std::wstring& instance, GraphicsEngineUse* use);
GraphicsShare SumGraphicsShare(const std::vector<GraphicsEngineUse>& uses, std::uint32_t own_process,
                               const std::function<std::string(std::uint32_t)>& name_of);
GraphicsShare AverageGraphicsShare(const std::vector<GraphicsShare>& shares);
std::string GraphicsShareReport(const GraphicsShare& share);
std::string GraphicsProgramName(const std::wstring& file_name);

class GraphicsShareMeter final {
 public:
  GraphicsShareMeter();
  ~GraphicsShareMeter();
  GraphicsShareMeter(const GraphicsShareMeter&) = delete;
  GraphicsShareMeter& operator=(const GraphicsShareMeter&) = delete;

  void Start(unsigned interval_ms = 10000);
  void Stop();
  std::string TakeReport();
  std::vector<GraphicsShare> TakeShares();
  std::uint64_t reports() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}

#endif
