#include "upscale-load.hpp"
#include <emscripten/emscripten.h>

EM_JS(int, raysynapse_upscale_group, (const char* path), {
    // The game packager keeps raw format 1 for older compiled loaders.
    Module['raysynapseUpscalePackedFormat'] = 2;
    const directory = UTF8ToString(path);
    const groups = Module['raysynapseUpscaleGroups'] ||= new Map();
    let group = groups.get(directory);
    if (!group) {
        group = { state: 0, error: "", fetched: true };
        groups.set(directory, group);
        Promise.resolve().then(() => fetch(locateFile('upscaling/shaders.json'))).then(async response => {
            if (!response.ok) throw Error('Upscaling shader group HTTP ' + response.status);
            const text = await response.text();
            if (text.length > 32 * 1024 * 1024) throw Error('Upscaling shader group exceeds 32 MiB');
            const data = JSON.parse(text);
            let entries;
            if (data.format === 2) {
                // Self-contained declaration packs use the same format as npm.
                // No base group or external declaration reference is accepted.
                const lines = typeof data.text === 'string' && data.text.length ? data.text.split('\n') : [];
                const index = (value, length) => Number.isSafeInteger(value) && value >= 0 && value < length;
                if (!Array.isArray(data.files) || !data.files.length || data.files.length > 512 ||
                    new Set(data.files).size !== data.files.length || data.files.some(name => typeof name !== 'string') ||
                    !Array.isArray(data.sets) || data.sets.some(set => !Array.isArray(set) || !set.length ||
                        new Set(set).size !== set.length || set.some(file => !index(file, data.files.length))) ||
                    !Array.isArray(data.of) || data.of.length !== lines.length || data.of.some(set => !index(set, data.sets.length)) ||
                    !Array.isArray(data.shared) || data.shared.length)
                    throw Error('Packed upscaling shader group references are invalid');
                const sources = data.files.map(() => []);
                let expanded = 0;
                lines.forEach((line, at) => {
                    const users = data.sets[data.of[at]];
                    expanded += (line.length + 1) * users.length;
                    if (expanded > 32 * 1024 * 1024) throw Error('Expanded upscaling shader group exceeds 32 MiB');
                    for (const file of users) sources[file].push(line);
                });
                entries = data.files.map((name, at) => [name, sources[at].join('\n')]);
            } else entries = Object.entries(data.files || {});
            const passes = ['clear','prepare-inputs','luma-tile','luma-global','shading-pyramid','shading-change','prepare-reactivity','luma-instability','accumulate'];
            const core = new Set([...passes.flatMap(pass => ['narrow','wide'].map(tier => 'fsr31-' + pass + '-' + tier + '.wgsl')),
                'upscale-bridge-vs.wgsl','upscale-finish-ps.wgsl','upscale-finish-linear-ps.wgsl','upscale-compose.wgsl',
                'upscale-snapshot.wgsl','upscale-composite.wgsl','upscale-reactive.wgsl',
                'upscale-reflection-mask.wgsl','upscale-reflection-snapshot.wgsl',
                'upscale-cloud-picture.wgsl','upscale-cloud-mask.wgsl']);
            const names = new Set(entries.map(([name]) => name));
            if ((data.format !== 1 && data.format !== 2) || typeof data.notice !== 'string' || !data.notice.includes('Copyright (C) 2026 Advanced Micro Devices, Inc.') ||
                [...core].some(name => !names.has(name)))
                throw Error('Upscaling shader group format or notice is missing');
            for (const [name, source] of entries)
                if ((!core.has(name) && !/^upscale-camera-[a-z0-9_-]+[.]wgsl$/.test(name)) || typeof source !== 'string' || !source.length)
                    throw Error('Invalid upscaling shader ' + name);
            FS.mkdirTree(directory);
            for (const [name, source] of entries) FS.writeFile(directory + '/' + name, source);
            group.state = 1;
        }).catch(error => { group.error = String(error.message || error); group.state = -1; });
    }
    return group.state;
});
EM_JS(void, raysynapse_upscale_error, (const char* path, char* output, unsigned capacity), {
    const message = Module['raysynapseUpscaleGroups']?.get(UTF8ToString(path))?.error || 'Upscaling shader group failed';
    stringToUTF8(message, output, capacity);
});
EM_JS(void, raysynapse_upscale_forget, (const char* path), {
    const directory = UTF8ToString(path), groups = Module['raysynapseUpscaleGroups'], group = groups?.get(directory);
    if (group?.fetched && group.state < 0) groups.delete(directory);
});

namespace raysynapse::webgpu {
void forgetUpscaleGroup(const std::filesystem::path& shaderDirectory) {
    raysynapse_upscale_forget(shaderDirectory.generic_string().c_str());
}
UpscaleGroupStatus upscaleGroup(const std::filesystem::path& shaderDirectory, std::string& error) {
    const auto path = shaderDirectory.generic_string();
    const int status = raysynapse_upscale_group(path.c_str());
    if (status < 0) {
        char message[2048]{};
        raysynapse_upscale_error(path.c_str(), message, sizeof(message));
        error = message;
        return UpscaleGroupStatus::failed;
    }
    error.clear();
    return status ? UpscaleGroupStatus::ready : UpscaleGroupStatus::loading;
}
}
