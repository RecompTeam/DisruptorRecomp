#include "game/movies/codec_library.h"

#include "game/movies/pack.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace disruptor::movies {

CodecLibrary::CodecLibrary(const std::filesystem::path& program) {
    if (program.empty()) return;
    const auto directory = std::filesystem::absolute(program) / "hd-codec";
    if (!plain_directory(directory)) return;
#ifdef _WIN32
    const auto file = directory / "DisruptorMovieDecoder.dll";
    if (!plain_file(file)) return;
    const HMODULE module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return;
    module_ = module;
    const auto entry = reinterpret_cast<HdDecoderEntry>(GetProcAddress(module, "disruptor_hd_decoder"));
#else
    const auto file = directory / "libDisruptorMovieDecoder.so";
    if (!plain_file(file)) return;
    module_ = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!module_) return;
    const auto entry = reinterpret_cast<HdDecoderEntry>(dlsym(module_, "disruptor_hd_decoder"));
#endif
    const HdDecoderApi* api = entry ? entry() : nullptr;
    if (api && api->abi == DISRUPTOR_HD_DECODER_ABI && api->open && api->read && api->close) api_ = api;
}

CodecLibrary::~CodecLibrary() {
    if (!module_) return;
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(module_));
#else
    dlclose(module_);
#endif
}

} // namespace disruptor::movies
