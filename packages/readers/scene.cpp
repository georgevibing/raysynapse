// Read an FBX or OBJ file with ufbx and hand it back as the JSON and the bytes of a glTF file.
// build.mjs compiles this to scene.wasm. convert.mjs calls it and adds the pictures.
// Lengths are metres, +Y is up and models face +Z, as in glTF.
#include "ufbx.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define API extern "C" __attribute__((used, visibility("default")))

namespace {
std::string json, problem;
std::vector<std::uint8_t> bin;

std::string_view text(ufbx_string s) { return {s.data, s.length}; }
std::string quoted(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\')
            out += '\\';
        if (static_cast<unsigned char>(c) < 32) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else
            out += c;
    }
    return out + '"';
}
std::string number(double x) {
    if (!std::isfinite(x))
        x = 0;
    char out[32];
    std::snprintf(out, sizeof out, "%.9g", x);
    return out;
}
template <class T, class F> std::string list(const T& items, F&& each) {
    std::string out = "[";
    for (const auto& item : items)
        out += (out.size() > 1 ? "," : "") + each(item);
    return out + "]";
}
template <class T> std::string numbers(const T& items) {
    return list(items, [](auto x) { return number(double(x)); });
}
float linear(double c) { return float(c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4)); }

// One array of the glTF file. Component types: 5123 u16, 5125 u32, 5126 float.
struct Accessors {
    std::string views, all;
    int count = 0;
    int view(const void* data, std::size_t bytes) {
        bin.resize((bin.size() + 3) / 4 * 4);
        views += (count ? "," : "") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(bin.size()) + ",\"byteLength\":" + std::to_string(bytes) + "}";
        bin.insert(bin.end(), static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + bytes);
        return count;
    }
    template <class T> int add(const std::vector<T>& data, int width, const char* type, bool range = false) {
        constexpr int component = sizeof(T) == 2 ? 5123 : std::is_same_v<T, float> ? 5126 : 5125;
        view(data.data(), data.size() * sizeof(T));
        all += (count ? "," : "") + std::string("{\"bufferView\":") + std::to_string(count) + ",\"componentType\":" + std::to_string(component) +
               ",\"count\":" + std::to_string(data.size() / width) + ",\"type\":\"" + type + "\"";
        if (range) {
            std::vector<double> low(width, INFINITY), high(width, -INFINITY);
            for (std::size_t i = 0; i < data.size(); ++i) {
                low[i % width] = std::min(low[i % width], double(data[i]));
                high[i % width] = std::max(high[i % width], double(data[i]));
            }
            all += ",\"min\":" + numbers(low) + ",\"max\":" + numbers(high);
        }
        all += "}";
        return count++;
    }
};

constexpr int INFLUENCES = 8;
struct Corner {
    float position[3], normal[3], uv[2], colour[4], weights[INFLUENCES];
    std::uint32_t joints[INFLUENCES], source;
};

struct Writer {
    const ufbx_scene& scene;
    const bool linearColours; // Blender writes colours in linear light and most other tools in sRGB.
    Accessors arrays;
    std::string meshes, skins, animations;
    int meshCount = 0, skinCount = 0, animationCount = 0, first = 0;
    std::vector<std::string> notes;
    struct Made {
        const ufbx_mesh* mesh;
        std::vector<const ufbx_material*> materials;
        int index;
    };
    std::vector<Made> made;
    std::vector<const ufbx_texture*> textures;

    void note(const char* text) {
        if (std::ranges::find(notes, text) == notes.end())
            notes.emplace_back(text);
    }
    int nodeOf(const ufbx_node* node) const { return int(node->typed_id) - first; }

    int skin(const ufbx_mesh& mesh, const ufbx_node& node, bool loose) {
        const auto& deformer = *mesh.skin_deformers[0];
        std::vector<int> joints;
        std::vector<float> binds;
        const auto joint = [&](const ufbx_node* bone, const ufbx_matrix& m) {
            joints.push_back(nodeOf(bone));
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 3; ++r)
                    binds.push_back(float(m.cols[c].v[r]));
                binds.push_back(c == 3);
            }
        };
        for (const auto* cluster : deformer.clusters)
            joint(cluster->bone_node ? cluster->bone_node : &node, cluster->bone_node ? cluster->geometry_to_bone : node.geometry_to_node);
        if (loose) // Vertices without a bone follow the mesh itself.
            joint(&node, node.geometry_to_node);
        const int bind = arrays.add(binds, 16, "MAT4");
        skins += (skinCount ? "," : "") + std::string("{\"inverseBindMatrices\":") + std::to_string(bind) + ",\"joints\":" + numbers(joints) + "}";
        return skinCount++;
    }

    // How much each shape of a channel shows at this weight, by the rule of ufbx_update_blend_channel.
    // Shapes in between follow each other, and the last one goes on beyond its end.
    static std::vector<double> shares(const ufbx_blend_channel& channel, double weight) {
        const auto& keys = channel.keyframes;
        const int count = int(keys.count), last = int(std::ranges::count_if(keys, [](const auto& key) { return key.target_weight < 0; })) - 1;
        std::vector<double> out(count);
        int before = weight > 0 ? last : last + 1 < count ? last + 1 : -1, after = -1; // -1 is the mesh without shapes.
        const auto at = [&](int i) { return i < 0 ? 0 : double(keys[i].target_weight); };
        if (weight > 0)
            for (int i = last + 1; i < count; ++i) {
                before = std::exchange(after, i);
                if (at(i) > weight)
                    break;
            }
        else
            for (int i = last; i >= 0; --i) {
                before = std::exchange(after, i);
                if (at(i) < weight)
                    break;
            }
        if (const double span = at(after) - at(before); span != 0) {
            const double part = (weight - at(before)) / span;
            if (before >= 0)
                out[before] = 1 - part;
            if (after >= 0)
                out[after] = part;
        }
        return out;
    }

    // Returns the mesh, or -1 for one without triangles. Says whether a vertex has no bone.
    int mesh(const ufbx_mesh& source, const ufbx_node& node, bool& loose) {
        const auto* deformer = source.skin_deformers.count ? source.skin_deformers[0] : nullptr;
        if (source.skin_deformers.count > 1)
            note("A mesh has several skins. Only the first is used.");
        std::vector<const ufbx_blend_shape*> shapes;
        std::string shapeNames;
        std::vector<double> weights;
        for (const auto* blend : source.blend_deformers)
            for (const auto* channel : blend->channels)
                for (std::size_t i = 0; const double part : shares(*channel, channel->weight)) {
                    shapes.push_back(channel->keyframes[i].shape);
                    const auto name = std::string(text(channel->name)) + (i + 1 < channel->keyframes.count ? " " + number(std::round(channel->keyframes[i].target_weight * 100)) : "");
                    shapeNames += (shapeNames.empty() ? "" : ",") + quoted(name);
                    weights.push_back(part);
                    ++i;
                }
        std::string primitives;
        std::vector<std::uint32_t> triangle(source.max_face_triangles * 3);
        for (const auto& part : source.material_parts) {
            if (!part.num_triangles)
                continue;
            const auto* material = part.index < node.materials.count ? node.materials[part.index] : part.index < source.materials.count ? source.materials[part.index] : nullptr;
            const auto* uvs = &source.vertex_uv;
            if (material && material->pbr.base_color.texture)
                for (const auto& set : source.uv_sets)
                    if (set.name.length && text(set.name) == text(material->pbr.base_color.texture->uv_set))
                        uvs = &set.vertex_uv;
            std::vector<Corner> corners;
            corners.reserve(part.num_triangles * 3);
            bool wide = false;
            for (const auto face : part.face_indices) {
                const auto count = ufbx_triangulate_face(triangle.data(), triangle.size(), &source, source.faces[face]);
                const auto flat = ufbx_vec3_normalize(ufbx_get_weighted_face_normal(&source.vertex_position, source.faces[face]));
                for (std::uint32_t i = 0; i < count * 3; ++i) {
                    const auto at = triangle[i], vertex = source.vertex_indices[at];
                    Corner c{};
                    const auto p = ufbx_get_vertex_vec3(&source.vertex_position, at);
                    auto n = source.vertex_normal.exists ? ufbx_get_vertex_vec3(&source.vertex_normal, at) : flat;
                    const auto unit = [](const ufbx_vec3& v) { return v.x * v.x + v.y * v.y + v.z * v.z > .5; };
                    if (!unit(n)) // Around corners without an area.
                        n = unit(flat) ? flat : ufbx_vec3{0, 1, 0};
                    for (int k = 0; k < 3; ++k) {
                        c.position[k] = float(p.v[k]);
                        c.normal[k] = float(n.v[k]);
                    }
                    if (uvs->exists) {
                        const auto uv = ufbx_get_vertex_vec2(uvs, at);
                        c.uv[0] = float(uv.x);
                        c.uv[1] = float(1 - uv.y);
                    }
                    if (source.vertex_color.exists) {
                        const auto rgba = ufbx_get_vertex_vec4(&source.vertex_color, at);
                        for (int k = 0; k < 4; ++k)
                            c.colour[k] = k < 3 ? linear(rgba.v[k]) : float(rgba.v[k]);
                    }
                    if (deformer) {
                        const auto& skinned = deformer->vertices[vertex]; // Sorted, the heaviest first.
                        float sum = 0;
                        const auto used = std::min<std::uint32_t>(skinned.num_weights, INFLUENCES);
                        for (std::uint32_t k = 0; k < used; ++k)
                            sum += float(deformer->weights[skinned.weight_begin + k].weight);
                        if (sum > 0)
                            for (std::uint32_t k = 0; k < used; ++k) {
                                const auto& w = deformer->weights[skinned.weight_begin + k];
                                c.weights[k] = float(w.weight) / sum;
                                c.joints[k] = c.weights[k] > 0 ? w.cluster_index : 0;
                                wide |= k > 3 && c.weights[k] > 0;
                            }
                        else {
                            loose = true;
                            c.joints[0] = std::uint32_t(deformer->clusters.count);
                            c.weights[0] = 1;
                        }
                    }
                    if (!shapes.empty())
                        c.source = vertex;
                    corners.push_back(c);
                }
            }
            if (corners.empty())
                continue;
            std::vector<std::uint32_t> indices(corners.size());
            ufbx_vertex_stream stream{corners.data(), corners.size(), sizeof(Corner)};
            ufbx_error error;
            const auto count = ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, &error);
            if (!count) {
                problem = "The file needs more memory than there is";
                return -1;
            }
            corners.resize(count);
            const auto pick = [&]<class T, std::size_t N>(T (Corner::*field)[N], std::size_t from, std::size_t width) {
                std::vector<T> out;
                out.reserve(count * width);
                for (const auto& c : corners)
                    out.insert(out.end(), (c.*field) + from, (c.*field) + from + width);
                return out;
            };
            const auto joints = [&](std::size_t from) {
                std::vector<std::uint16_t> out;
                for (const auto& c : corners)
                    out.insert(out.end(), c.joints + from, c.joints + from + 4);
                return out;
            };
            std::string attributes = "\"POSITION\":" + std::to_string(arrays.add(pick(&Corner::position, 0, 3), 3, "VEC3", true));
            attributes += ",\"NORMAL\":" + std::to_string(arrays.add(pick(&Corner::normal, 0, 3), 3, "VEC3"));
            if (uvs->exists)
                attributes += ",\"TEXCOORD_0\":" + std::to_string(arrays.add(pick(&Corner::uv, 0, 2), 2, "VEC2"));
            if (source.vertex_color.exists)
                attributes += ",\"COLOR_0\":" + std::to_string(arrays.add(pick(&Corner::colour, 0, 4), 4, "VEC4"));
            if (deformer)
                for (int set = 0; set < (wide ? 2 : 1); ++set) {
                    attributes += ",\"JOINTS_" + std::to_string(set) + "\":" + std::to_string(arrays.add(joints(set * 4), 4, "VEC4"));
                    attributes += ",\"WEIGHTS_" + std::to_string(set) + "\":" + std::to_string(arrays.add(pick(&Corner::weights, set * 4, 4), 4, "VEC4"));
                }
            std::string targets;
            for (const auto* shape : shapes) {
                std::vector<float> moved(source.num_vertices * 3), turned(shape->normal_offsets.count ? source.num_vertices * 3 : 0);
                for (std::size_t i = 0; i < shape->num_offsets; ++i)
                    for (int k = 0; k < 3; ++k) {
                        moved[shape->offset_vertices[i] * 3 + k] = float(shape->position_offsets[i].v[k]);
                        if (!turned.empty())
                            turned[shape->offset_vertices[i] * 3 + k] = float(shape->normal_offsets[i].v[k]);
                    }
                const auto spread = [&](const std::vector<float>& from) {
                    std::vector<float> out;
                    out.reserve(count * 3);
                    for (const auto& c : corners)
                        out.insert(out.end(), &from[c.source * 3], &from[c.source * 3] + 3);
                    return out;
                };
                targets += (targets.empty() ? "" : ",") + std::string("{\"POSITION\":") + std::to_string(arrays.add(spread(moved), 3, "VEC3", true));
                if (!turned.empty())
                    targets += ",\"NORMAL\":" + std::to_string(arrays.add(spread(turned), 3, "VEC3"));
                targets += "}";
            }
            primitives += (primitives.empty() ? "" : ",") + std::string("{\"attributes\":{") + attributes + "},\"indices\":" + std::to_string(arrays.add(indices, 1, "SCALAR"));
            if (material)
                primitives += ",\"material\":" + std::to_string(material->typed_id);
            if (!targets.empty())
                primitives += ",\"targets\":[" + targets + "]";
            primitives += "}";
        }
        if (primitives.empty())
            return -1;
        meshes += (meshCount ? "," : "") + std::string("{\"name\":") + quoted(text(source.name.length ? source.name : node.name)) + ",\"primitives\":[" + primitives + "]";
        if (!shapes.empty())
            meshes += ",\"weights\":" + numbers(weights) + ",\"extras\":{\"targetNames\":[" + shapeNames + "]}";
        meshes += "}";
        return meshCount++;
    }

    std::string nodes() {
        std::string out;
        for (const auto* node : scene.nodes) {
            if (node->is_root && first)
                continue;
            out += (out.empty() ? "" : ",") + std::string("{\"name\":") + quoted(text(node->name));
            const auto& t = node->local_transform;
            if (t.translation.x || t.translation.y || t.translation.z)
                out += ",\"translation\":" + numbers(t.translation.v);
            if (t.rotation.x || t.rotation.y || t.rotation.z)
                out += ",\"rotation\":" + numbers(t.rotation.v);
            if (t.scale.x != 1 || t.scale.y != 1 || t.scale.z != 1)
                out += ",\"scale\":" + numbers(t.scale.v);
            if (node->children.count)
                out += ",\"children\":" + list(node->children, [&](const ufbx_node* child) { return std::to_string(nodeOf(child)); });
            if (node->light)
                note("Its lights are left out.");
            if (node->camera)
                note("Its cameras are left out.");
            if (node->mesh && !node->visible)
                note("Hidden meshes are left out.");
            else if (node->mesh) {
                const std::vector<const ufbx_material*> materials(node->materials.begin(), node->materials.end());
                const bool skinned = node->mesh->skin_deformers.count;
                const auto same = std::ranges::find_if(made, [&](const Made& m) { return !skinned && m.mesh == node->mesh && m.materials == materials; });
                bool loose = false;
                const int index = same != made.end() ? same->index : mesh(*node->mesh, *node, loose);
                if (same == made.end())
                    made.push_back({node->mesh, materials, index});
                if (index >= 0)
                    out += ",\"mesh\":" + std::to_string(index);
                if (index >= 0 && skinned)
                    out += ",\"skin\":" + std::to_string(skin(*node->mesh, *node, loose));
            }
            out += "}";
        }
        return out;
    }

    void clips() {
        for (const auto* stack : scene.anim_stacks) {
            ufbx_bake_opts options{};
            options.trim_start_time = true;
            options.key_reduction_enabled = true;
            options.key_reduction_rotation = true;
            ufbx_error error;
            auto* baked = ufbx_bake_anim(&scene, stack->anim, &options, &error);
            if (!baked)
                continue;
            std::string samplers, channels;
            int samplerCount = 0;
            const auto channel = [&](int node, const char* path, const std::vector<float>& times, const std::vector<float>& values, int width, const char* type) {
                const int in = arrays.add(times, 1, "SCALAR", true), out = arrays.add(values, width, type);
                samplers += (samplerCount ? "," : "") + std::string("{\"input\":") + std::to_string(in) + ",\"output\":" + std::to_string(out) + "}";
                channels += (samplerCount ? "," : "") + std::string("{\"sampler\":") + std::to_string(samplerCount) + ",\"target\":{\"node\":" + std::to_string(node) + ",\"path\":\"" + path + "\"}}";
                ++samplerCount;
            };
            bool moves = false;
            const auto track = [&]<class K>(int node, const char* path, const K& keys, bool constant, const double* rest, int width) {
                if (!keys.count)
                    return;
                bool changed = !constant;
                for (int k = 0; k < width; ++k)
                    changed |= std::abs(keys[0].value.v[k] - rest[k]) > 1e-6;
                if (!changed)
                    return;
                moves |= !constant;
                std::vector<float> times, values;
                for (std::size_t i = 0; i < keys.count; ++i) {
                    auto key = keys[i];
                    if (key.time < 0) { // Before the clip. Only its value at the start counts.
                        if (i + 1 < keys.count && keys[i + 1].time <= 0)
                            continue;
                        if (i + 1 < keys.count) {
                            const double part = -key.time / (keys[i + 1].time - key.time);
                            double sign = 1, dot = 0, length = 0;
                            for (int k = 0; k < width; ++k)
                                dot += key.value.v[k] * keys[i + 1].value.v[k];
                            sign = width == 4 && dot < 0 ? -1 : 1;
                            for (int k = 0; k < width; ++k) {
                                key.value.v[k] += (keys[i + 1].value.v[k] * sign - key.value.v[k]) * part;
                                length += key.value.v[k] * key.value.v[k];
                            }
                            for (int k = 0; k < width && width == 4; ++k)
                                key.value.v[k] /= std::sqrt(length);
                        }
                        key.time = 0;
                    }
                    const auto time = float(key.time);
                    if (!times.empty() && !(time > times.back()))
                        continue;
                    double sign = 1;
                    if (width == 4 && !values.empty()) { // The short way round.
                        double dot = 0;
                        for (int k = 0; k < 4; ++k)
                            dot += key.value.v[k] * values[values.size() - 4 + k];
                        sign = dot < 0 ? -1 : 1;
                    }
                    times.push_back(time);
                    for (int k = 0; k < width; ++k)
                        values.push_back(float(key.value.v[k] * sign));
                }
                channel(node, path, times, values, width, width == 4 ? "VEC4" : "VEC3");
            };
            for (const auto& node : baked->nodes) {
                const auto* target = scene.nodes[node.typed_id];
                if (target->is_root && first)
                    continue;
                const auto& rest = target->local_transform;
                track(nodeOf(target), "translation", node.translation_keys, node.constant_translation, rest.translation.v, 3);
                track(nodeOf(target), "rotation", node.rotation_keys, node.constant_rotation, rest.rotation.v, 4);
                track(nodeOf(target), "scale", node.scale_keys, node.constant_scale, rest.scale.v, 3);
            }
            for (const auto* node : scene.nodes) {
                if (!node->mesh || !node->visible)
                    continue;
                std::vector<const ufbx_blend_channel*> shapes;
                bool animated = false;
                for (const auto* blend : node->mesh->blend_deformers)
                    for (const auto* shape : blend->channels)
                        if (shape->keyframes.count) {
                            shapes.push_back(shape);
                            for (const auto& element : baked->elements)
                                if (element.element_id == shape->element_id)
                                    animated |= std::ranges::any_of(element.props, [](const auto& prop) { return !prop.constant_value; });
                        }
                if (!animated)
                    continue;
                std::vector<float> times, values;
                const int frames = std::max(1, int(std::ceil(baked->playback_duration * 30 - 1e-6)));
                for (int i = 0; i <= frames; ++i) {
                    const double time = std::min(i / 30., baked->playback_duration);
                    if (!times.empty() && !(float(time) > times.back()))
                        continue;
                    times.push_back(float(time));
                    for (const auto* shape : shapes)
                        for (const double part : shares(*shape, ufbx_evaluate_blend_weight(stack->anim, shape, baked->playback_time_begin + time)))
                            values.push_back(float(part));
                }
                moves = true;
                channel(nodeOf(node), "weights", times, values, 1, "SCALAR");
            }
            if (samplerCount && moves) {
                // Blender writes "Armature|Walk". Keep "Walk" where that is still a name of its own.
                auto name = text(stack->name);
                if (const auto bar = name.rfind('|'); bar != name.npos && bar + 1 < name.size()) {
                    const auto end = name.substr(bar + 1);
                    if (std::ranges::count_if(scene.anim_stacks, [&](const ufbx_anim_stack* other) {
                            const auto all = text(other->name);
                            return all == end || (all.size() > end.size() && all.ends_with(end) && all[all.size() - end.size() - 1] == '|');
                        }) == 1)
                        name = end;
                }
                animations += (animationCount++ ? "," : "") + std::string("{\"name\":") + quoted(name) + ",\"samplers\":[" + samplers + "],\"channels\":[" + channels + "]}";
            }
            ufbx_free_baked_anim(baked);
        }
    }

    // A texture by its number in extras.pictures, where convert.mjs finds the file.
    std::string map(const ufbx_material_map& map) {
        const auto* texture = map.texture;
        if (texture && !texture->has_file && texture->file_textures.count)
            texture = texture->file_textures[0];
        if (!texture || map.feature_disabled || (!texture->has_file && !texture->content.size))
            return "null";
        auto at = std::ranges::find(textures, texture);
        if (at == textures.end())
            at = textures.insert(textures.end(), texture);
        return std::to_string(at - textures.begin());
    }
    // Maya connects how clear a surface is. Other tools connect how solid it is to the same input.
    bool fromMaya() const { return text(scene.metadata.original_application.name).contains("Maya") || text(scene.metadata.latest_application.name).contains("Maya"); }
    std::string materials() {
        return list(scene.materials, [&](const ufbx_material* m) {
            const auto& p = m->pbr;
            const auto colour = [&](double c) { return linearColours ? float(c) : linear(c); };
            const auto scaled = [&](const ufbx_material_map& value, const ufbx_material_map& factor, double fallback) {
                const double f = factor.has_value ? factor.value_real : 1;
                std::array<double, 3> out;
                for (int k = 0; k < 3; ++k)
                    out[k] = value.has_value ? colour(value.value_vec3.v[k]) * f : fallback;
                return numbers(out);
            };
            const bool shiny = m->features.pbr.enabled || p.roughness.has_value;
            const bool glossy = m->features.roughness_as_glossiness.enabled && p.glossiness.has_value;
            const double roughness = glossy ? 1 - p.glossiness.value_real : shiny ? p.roughness.value_real : .8;
            // Phong and Lambert say how clear a surface is. All clear is what tools write when nobody set it.
            const auto &clear = m->fbx.transparency_color, &much = m->fbx.transparency_factor;
            const bool old = !p.opacity.has_value && !p.opacity.texture && (clear.has_value || clear.texture);
            const double gone = old && clear.has_value ? (clear.value_vec3.x + clear.value_vec3.y + clear.value_vec3.z) / 3 * (much.has_value ? much.value_real : 1) : 0;
            const double opacity = old ? (gone < 1 ? 1 - gone : 1) : p.opacity.has_value ? p.opacity.value_real : 1;
            const auto cut = old ? map(clear.texture ? clear : much) : map(p.opacity);
            const auto coat = [&](const ufbx_material_map& map) { return m->features.coat.enabled && map.has_value ? map.value_real : 0; };
            return "{\"name\":" + quoted(text(m->name)) + ",\"base\":" + scaled(p.base_color, p.base_factor, .8) + ",\"baseMap\":" + map(p.base_color) +
                   ",\"roughness\":" + number(std::clamp(roughness, 0., 1.)) + ",\"roughnessMap\":" + map(p.roughness) + ",\"glossMap\":" + map(p.glossiness) +
                   ",\"metal\":" + number(p.metalness.has_value ? std::clamp(p.metalness.value_real, 0., 1.) : 0) + ",\"metalMap\":" + map(p.metalness) +
                   ",\"normalMap\":" + map(p.normal_map) + ",\"occlusionMap\":" + map(p.ambient_occlusion) +
                   ",\"glow\":" + scaled(p.emission_color, p.emission_factor, 0) + ",\"glowMap\":" + map(p.emission_color) +
                   ",\"glowFactor\":" + number(p.emission_factor.has_value ? p.emission_factor.value_real : 1) +
                   ",\"opacity\":" + number(std::clamp(opacity, 0., 1.)) + ",\"opacityMap\":" + cut + ",\"whiteIsClear\":" + (old && fromMaya() ? "true" : "false") +
                   ",\"coat\":" + number(coat(p.coat_factor)) + ",\"coatRoughness\":" + number(coat(p.coat_roughness)) +
                   ",\"unlit\":" + (m->features.unlit.enabled ? "true" : "false") + ",\"twoSided\":" + (m->features.double_sided.enabled ? "true" : "false") + "}";
        });
    }
    std::string pictures() {
        return list(textures, [&](const ufbx_texture* t) {
            // From FBX's texture space, where V goes up, to glTF's.
            const auto& m = t->uv_to_texture;
            const std::array<double, 6> move{m.m00, -m.m01, m.m01 + m.m03, -m.m10, m.m11, 1 - m.m11 - m.m13};
            std::string out = "{\"files\":[" + quoted(text(t->relative_filename)) + "," + quoted(text(t->filename)) + "," + quoted(text(t->absolute_filename)) + "]";
            if (t->content.size) {
                out += ",\"at\":" + std::to_string(bin.size()) + ",\"size\":" + std::to_string(t->content.size);
                const auto* data = static_cast<const std::uint8_t*>(t->content.data);
                bin.insert(bin.end(), data, data + t->content.size);
            }
            if (t->has_uv_transform)
                out += ",\"move\":" + numbers(move);
            return out + ",\"clamp\":[" + (t->wrap_u == UFBX_WRAP_CLAMP ? "true" : "false") + "," + (t->wrap_v == UFBX_WRAP_CLAMP ? "true" : "false") + "]}";
        });
    }

    void write() {
        const auto& root = scene.root_node->local_transform;
        const auto still = root.translation.x == 0 && root.translation.y == 0 && root.translation.z == 0 && root.rotation.w == 1 && root.scale.x == 1 && root.scale.y == 1 && root.scale.z == 1;
        first = still ? 1 : 0; // The file's own root says nothing then.
        const auto allNodes = nodes();
        if (!problem.empty())
            return;
        clips();
        const auto finishes = materials(), images = pictures();
        const auto roots = first ? list(scene.root_node->children, [&](const ufbx_node* node) { return std::to_string(nodeOf(node)); }) : std::string("[0]");
        json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"RaySynapse\"},\"scene\":0,\"scenes\":[{\"nodes\":" + roots + "}],\"nodes\":[" + allNodes + "],\"meshes\":[" + meshes +
               "],\"skins\":[" + skins + "],\"animations\":[" + animations + "],\"accessors\":[" + arrays.all + "],\"bufferViews\":[" + arrays.views + "],\"extras\":{\"materials\":" + finishes +
               ",\"pictures\":" + images + ",\"notes\":" + list(notes, [](const std::string& s) { return quoted(s); }) + "}}";
    }
};
} // namespace

API void* take(std::size_t size) { return std::malloc(size); }
API void drop(void* data) { std::free(data); }
// materials holds the .mtl files of an OBJ. Returns 0, or 1 with the reason in answer(2).
API int convert(const void* data, std::size_t size, const void* materials, std::size_t materialSize, int linearMaterials) {
    json.clear();
    bin.clear();
    problem.clear();
    ufbx_load_opts options{};
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1;
    options.obj_axes = ufbx_axes_right_handed_y_up;
    options.obj_unit_meters = 1;
    options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_MODIFY_GEOMETRY;
    options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;
    options.generate_missing_normals = true;
    options.normalize_normals = true;
    options.clean_skin_weights = true;
    options.use_blender_pbr_material = true;
    options.obj_mtl_data = {materials, materialSize};
    ufbx_error error;
    auto* scene = ufbx_load_memory(data, size, &options, &error);
    if (!scene) {
        problem = std::string(text(error.description));
        if (error.info_length)
            problem += " (" + std::string(error.info, error.info_length) + ")";
        return 1;
    }
    const auto by = scene->metadata.exporter;
    Writer{*scene, linearMaterials || by == UFBX_EXPORTER_BLENDER_BINARY || by == UFBX_EXPORTER_BLENDER_ASCII}.write();
    ufbx_free_scene(scene);
    return !problem.empty();
}
API const void* answer(int which) { return which == 0 ? static_cast<const void*>(json.data()) : which == 1 ? static_cast<const void*>(bin.data()) : problem.data(); }
API std::size_t answerSize(int which) { return which == 0 ? json.size() : which == 1 ? bin.size() : problem.size(); }
