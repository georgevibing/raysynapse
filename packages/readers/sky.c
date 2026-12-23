// Read an OpenEXR picture with OpenEXR's own C core and hand it back as linear RGB.
// build.mjs compiles this to sky.wasm. ../exr.mjs calls it.
#include "openexr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define API __attribute__((used, visibility("default")))

typedef struct { const uint8_t* data; int64_t size; } Bytes;
static char problem[256];
static float* pixels;
static int32_t width, height;

static int64_t readBytes(exr_const_context_t file, void* user, void* out, uint64_t size, uint64_t at, exr_stream_error_func_ptr_t failed) {
    const Bytes* b = user;
    (void)file, (void)failed;
    if (at >= (uint64_t)b->size)
        return 0;
    if (size > (uint64_t)b->size - at)
        size = (uint64_t)b->size - at;
    memcpy(out, b->data + at, size);
    return (int64_t)size;
}
static int64_t sizeOf(exr_const_context_t file, void* user) { (void)file; return ((const Bytes*)user)->size; }
static void quiet(exr_const_context_t file, exr_result_t code, const char* text) {
    (void)file, (void)code;
    snprintf(problem, sizeof problem, "%s", text);
}

// High-Throughput JPEG 2000 needs a C++ library of its own and is rare in skies.
exr_result_t internal_exr_undo_ht(exr_decode_pipeline_t* pipe, const void* packed, uint64_t packedSize, void* out, uint64_t outSize) {
    (void)pipe, (void)packed, (void)packedSize, (void)out, (void)outSize;
    snprintf(problem, sizeof problem, "it is compressed with HTJ2K");
    return EXR_ERR_FEATURE_NOT_IMPLEMENTED;
}

// "R", or "layer.R" in a file that has only layers. 3 is brightness alone.
static int slotOf(const char* name) {
    const char* dot = strrchr(name, '.');
    const char* last = dot ? dot + 1 : name;
    return !strcmp(last, "R") ? 0 : !strcmp(last, "G") ? 1 : !strcmp(last, "B") ? 2 : !strcmp(last, "Y") ? 3 : -1;
}

API void* take(size_t size) { return malloc(size); }
API void drop(void* data) { free(data); }

static exr_result_t decode(exr_context_t file) {
    exr_attr_box2i_t box;
    exr_storage_t storage;
    exr_result_t rv = exr_get_data_window(file, 0, &box);
    if (!rv) rv = exr_get_storage(file, 0, &storage);
    if (rv) return rv;
    width = box.max.x - box.min.x + 1;
    height = box.max.y - box.min.y + 1;
    if (width < 1 || height < 1 || width > 32768 || height > 32768) {
        snprintf(problem, sizeof problem, "it is %d x %d pixels", width, height);
        return EXR_ERR_INVALID_ARGUMENT;
    }
    if (storage != EXR_STORAGE_SCANLINE && storage != EXR_STORAGE_TILED) {
        snprintf(problem, sizeof problem, "it holds deep pixels");
        return EXR_ERR_FEATURE_NOT_IMPLEMENTED;
    }
    pixels = calloc((size_t)width * height, 3 * sizeof(float));
    if (!pixels) return EXR_ERR_OUT_OF_MEMORY;
    const char* chosen[4] = {0};
    const exr_attr_chlist_t* channels;
    if ((rv = exr_get_channels(file, 0, &channels))) return rv;
    for (int c = 0; c < channels->num_channels; ++c) {
        const char* name = channels->entries[c].name.str;
        const int slot = slotOf(name);
        if (slot >= 0 && (!chosen[slot] || strlen(name) < strlen(chosen[slot]))) chosen[slot] = name;
    }
    const int grey = !(chosen[0] && chosen[1] && chosen[2]);
    if (grey && !chosen[3]) {
        snprintf(problem, sizeof problem, "it has no R, G and B channels");
        return EXR_ERR_INVALID_ARGUMENT;
    }
    int32_t perChunk = 1, columns = 1, rows, tileWidth = width, tileHeight = 0, levelX = 0, levelY = 0;
    if (storage == EXR_STORAGE_TILED) {
        rv = exr_get_tile_sizes(file, 0, 0, 0, &tileWidth, &tileHeight);
        if (rv) return rv;
        columns = (width + tileWidth - 1) / tileWidth;
        rows = (height + tileHeight - 1) / tileHeight;
    } else {
        if ((rv = exr_get_scanlines_per_chunk(file, 0, &perChunk))) return rv;
        tileHeight = perChunk;
        rows = (height + perChunk - 1) / perChunk;
    }
    exr_decode_pipeline_t pipe = EXR_DECODE_PIPELINE_INITIALIZER;
    int begun = 0;
    for (int32_t row = 0; !rv && row < rows; ++row)
        for (int32_t column = 0; !rv && column < columns; ++column) {
            exr_chunk_info_t chunk;
            rv = storage == EXR_STORAGE_TILED ? exr_read_tile_chunk_info(file, 0, column, row, levelX, levelY, &chunk)
                                              : exr_read_scanline_chunk_info(file, 0, box.min.y + row * perChunk, &chunk);
            if (rv) break;
            rv = begun ? exr_decoding_update(file, 0, &chunk, &pipe) : exr_decoding_initialize(file, 0, &chunk, &pipe);
            if (rv) break;
            float* start = pixels + ((size_t)row * tileHeight * width + (size_t)column * tileWidth) * 3;
            for (int c = 0; c < pipe.channel_count; ++c) {
                exr_coding_channel_info_t* channel = &pipe.channels[c];
                int slot = -1;
                for (int k = 0; k < 4; ++k)
                    if (chosen[k] && !strcmp(chosen[k], channel->channel_name)) slot = k;
                if (channel->x_samples != 1 || channel->y_samples != 1) slot = -1;
                const int used = grey ? slot == 3 : slot >= 0 && slot < 3;
                channel->decode_to_ptr = used ? (uint8_t*)(start + (grey ? 0 : slot)) : NULL;
                channel->user_pixel_stride = 3 * sizeof(float);
                channel->user_line_stride = width * 3 * (int32_t)sizeof(float);
                channel->user_bytes_per_element = sizeof(float);
                channel->user_data_type = EXR_PIXEL_FLOAT;
            }
            if (!begun) rv = exr_decoding_choose_default_routines(file, 0, &pipe);
            begun = 1;
            if (!rv) rv = exr_decoding_run(file, 0, &pipe);
        }
    if (begun) exr_decoding_destroy(file, &pipe);
    if (!rv && grey)
        for (size_t i = 0; i < (size_t)width * height; ++i) pixels[i * 3 + 1] = pixels[i * 3 + 2] = pixels[i * 3];
    return rv;
}

// Returns 0, or 1 with the reason in answer(1).
API int convert(const void* data, size_t size) {
    free(pixels);
    pixels = NULL;
    problem[0] = 0;
    Bytes bytes = {data, (int64_t)size};
    exr_context_initializer_t with = EXR_DEFAULT_CONTEXT_INITIALIZER;
    with.user_data = &bytes;
    with.read_fn = readBytes;
    with.size_fn = sizeOf;
    with.error_handler_fn = quiet;
    exr_context_t file = NULL;
    exr_result_t rv = exr_start_read(&file, "sky.exr", &with);
    if (!rv) rv = decode(file);
    if (file) exr_finish(&file);
    if (rv && !problem[0]) snprintf(problem, sizeof problem, "%s", exr_get_default_error_message(rv));
    return rv != 0;
}
API const void* answer(int which) { return which == 0 ? (const void*)pixels : problem; }
API size_t answerSize(int which) { return which == 0 ? (size_t)width * height * 3 * sizeof(float) : strlen(problem); }
API int32_t pictureWidth(void) { return width; }
API int32_t pictureHeight(void) { return height; }
