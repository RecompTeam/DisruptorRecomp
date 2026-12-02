set(DISRUPTOR_HD_CATALOG_URL "" CACHE STRING "Override the optional HD movie pack's project catalog URL")
if(WIN32)
    set(media_platform windows-x64)
else()
    set(media_platform linux-x64)
endif()
set(DISRUPTOR_HD_CODEC_DIR "${PROJECT_SOURCE_DIR}/build/hd-codec/${media_platform}/hd-codec" CACHE PATH
    "Directory produced by tools/build_hd_codec.sh")

function(disruptor_media_library target)
    cmake_parse_arguments(PARSE_ARGV 1 MEDIA "STATIC_RUNTIME" "" "")
    add_library(${target} STATIC
        "${PROJECT_SOURCE_DIR}/src/game/movies/pack.cpp"
        "${PROJECT_SOURCE_DIR}/src/game/movies/codec_library.cpp"
        "${PROJECT_SOURCE_DIR}/src/game/movies/playback.cpp"
        "${PSXRECOMP_ROOT}/runtime/src/psx_sha256.c"
        "${PSXRECOMP_ROOT}/runtime/src/psx_sha256_file.cpp")
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/src" PRIVATE
        "${PSXRECOMP_ROOT}/runtime/include" "${PSXRECOMP_ROOT}/recompiler/lib/toml11")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_link_libraries(${target} PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(${target} PUBLIC bcrypt)
    endif()
    if(MSVC AND MEDIA_STATIC_RUNTIME)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endfunction()

function(disruptor_stage_hd_codec target)
    if(IS_DIRECTORY "${DISRUPTOR_HD_CODEC_DIR}")
        file(GLOB codec_files LIST_DIRECTORIES FALSE CONFIGURE_DEPENDS "${DISRUPTOR_HD_CODEC_DIR}/*")
        set(source_command "")
        if(EXISTS "${DISRUPTOR_HD_CODEC_DIR}/../hd-codec-sources.tar")
            set(source_command COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${DISRUPTOR_HD_CODEC_DIR}/../hd-codec-sources.tar" "$<TARGET_FILE_DIR:${target}>/hd-codec-sources.tar")
        elseif(DISRUPTOR_HD_CATALOG_URL)
            message(FATAL_ERROR "The HD codec must have its corresponding source archive")
        endif()
        set(stage "${target}-hd-codec-stage")
        add_custom_target(${stage}
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/hd-codec"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${codec_files} "$<TARGET_FILE_DIR:${target}>/hd-codec"
            ${source_command} VERBATIM)
        if(target STREQUAL "disruptor-launcher" AND TARGET psx-runtime-hd-codec-stage)
            add_dependencies(${stage} psx-runtime-hd-codec-stage)
        endif()
        add_dependencies(${target} ${stage})
    elseif(DISRUPTOR_HD_CATALOG_URL)
        message(FATAL_ERROR "The published HD pack requires the decoder built by tools/build_hd_codec.sh")
    endif()
endfunction()
