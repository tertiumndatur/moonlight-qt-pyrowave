#include "pyrowave_bitstream.h"

#include <SDL.h>

bool assemblePyroWaveBitstream(PDECODE_UNIT du,
                               std::vector<std::uint8_t>& bitstream)
{
    for (PLENTRY entry = du->bufferList; entry != nullptr; entry = entry->next) {
        if (entry->length <= 0) {
            continue;
        }

        const auto* begin = reinterpret_cast<const std::uint8_t*>(entry->data);
        bitstream.insert(bitstream.end(), begin, begin + entry->length);
    }

    if (bitstream.empty()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave frame %d has an empty payload",
                    du->frameNumber);
        return false;
    }

    return true;
}
