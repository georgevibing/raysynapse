# Unicode HUD text. stb_truetype is compiled into this library only.
if(RAYSYNAPSE_INSTALL)
    find_path(STB_TRUETYPE_INCLUDE_DIR stb_truetype.h PATH_SUFFIXES stb REQUIRED)
else()
    include(FetchContent)
    FetchContent_Declare(stb_truetype
        # The same file from two servers, because each is busy at times.
        URL https://raw.githubusercontent.com/nothings/stb/31c1ad37456438565541f4919958214b6e762fb4/stb_truetype.h
            https://cdn.jsdelivr.net/gh/nothings/stb@31c1ad37456438565541f4919958214b6e762fb4/stb_truetype.h
        URL_HASH SHA256=ecd30b05e0dd4fea3a13c26810dd9e1992dc379049482c393d5a19e6b5090aab
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(stb_truetype)
    set(STB_TRUETYPE_INCLUDE_DIR "${stb_truetype_SOURCE_DIR}")
endif()
add_library(engine-text STATIC fonts.cpp)
add_library(engine::text ALIAS engine-text)
target_link_libraries(engine-text PUBLIC engine::render)
target_include_directories(engine-text SYSTEM PRIVATE "${STB_TRUETYPE_INCLUDE_DIR}")
if(MSVC)
    target_compile_options(engine-text PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(engine-text PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(BUILD_TESTING)
    add_executable(engine-text-tests tests.cpp)
    target_link_libraries(engine-text-tests PRIVATE engine::text)
    if(MSVC)
        target_compile_options(engine-text-tests PRIVATE /utf-8)
    endif()
    if(EMSCRIPTEN)
        target_link_options(engine-text-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    endif()
    add_test(NAME engine-text-tests COMMAND engine-text-tests)
endif()
