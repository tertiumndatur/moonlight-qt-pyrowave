#pragma once

#include "decoder.h"

#include <cstdint>
#include <vector>

bool assemblePyroWaveBitstream(PDECODE_UNIT du,
                               std::vector<std::uint8_t>& bitstream);
