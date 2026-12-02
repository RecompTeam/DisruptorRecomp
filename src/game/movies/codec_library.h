#pragma once

#include "game/movies/decoder_api.h"

#include <filesystem>

namespace disruptor::movies {

class CodecLibrary {
public:
    explicit CodecLibrary(const std::filesystem::path& program);
    ~CodecLibrary();
    CodecLibrary(const CodecLibrary&) = delete;
    CodecLibrary& operator=(const CodecLibrary&) = delete;
    const HdDecoderApi* api() const { return api_; }
private:
    void* module_ = nullptr;
    const HdDecoderApi* api_ = nullptr;
};

} // namespace disruptor::movies
