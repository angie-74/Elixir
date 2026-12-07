// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_PROCESS_AUDIO_H_
#define ELIXIR_MAC_PROCESS_AUDIO_H_

#include <string>

namespace elixir::mac {

std::string AudioEndpointName(const std::string& endpoint_id);

void SetProcessAudioMuted(bool muted);
int ProcessAudioSessionsMuted();

}

#endif
