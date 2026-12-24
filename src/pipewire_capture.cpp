#include "pipewire_capture.hpp"

#include "audio_buffer.hpp"
#include "problem.hpp"
#include "text.hpp"

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace captionear {
namespace {

void init_pipewire() {
    static const bool done = [] {
        pw_init(nullptr, nullptr);
        return true;
    }();
    (void)done;
}

std::string_view prop(const spa_dict* props, const char* key) {
    const char* value = props ? spa_dict_lookup(props, key) : nullptr;
    return value ? std::string_view(value) : std::string_view();
}

std::uint32_t prop_id(const spa_dict* props, const char* key) {
    const char* value = props ? spa_dict_lookup(props, key) : nullptr;
    std::uint32_t id = PW_ID_ANY;
    return value && spa_atou32(value, &id, 10) ? id : PW_ID_ANY;
}

struct ThreadLoopDeleter {
    void operator()(pw_thread_loop* loop) const { pw_thread_loop_destroy(loop); }
};
struct ContextDeleter {
    void operator()(pw_context* context) const { pw_context_destroy(context); }
};
struct CoreDeleter {
    void operator()(pw_core* core) const { pw_core_disconnect(core); }
};
struct StreamDeleter {
    void operator()(pw_stream* stream) const { pw_stream_destroy(stream); }
};
struct ProxyDeleter {
    template <typename T>
    void operator()(T* proxy) const { pw_proxy_destroy(reinterpret_cast<pw_proxy*>(proxy)); }
};

/// A listener that unhooks itself. Zero-initialised hooks are safe to remove.
struct Hook {
    spa_hook hook{};
    Hook() = default;
    Hook(const Hook&) = delete;
    Hook& operator=(const Hook&) = delete;
    ~Hook() { remove(); }
    void remove() {
        if (hook.link.next) spa_hook_remove(&hook);
        hook = {};
    }
};

class LoopLock {
public:
    explicit LoopLock(pw_thread_loop* loop) : loop_(loop) { pw_thread_loop_lock(loop_); }
    ~LoopLock() { pw_thread_loop_unlock(loop_); }
    LoopLock(const LoopLock&) = delete;
    LoopLock& operator=(const LoopLock&) = delete;

private:
    pw_thread_loop* loop_;
};

struct Node {
    enum class Kind { app, sink, microphone };
    Kind kind = Kind::app;
    std::string name;  // what the user knows it as
    std::string node_name;
};

struct Port {
    std::uint32_t node = PW_ID_ANY;
    bool output = false;
    bool monitor = false;  // what an output plays, not what a microphone hears
};

struct Link {
    std::uint32_t from = PW_ID_ANY;  // nodes
    std::uint32_t to = PW_ID_ANY;
    std::uint32_t from_port = PW_ID_ANY;
};

/// A node we get more details of than PipeWire's list of nodes has.
struct NodeDetails {
    std::unique_ptr<pw_node, ProxyDeleter> proxy;
    std::string link_group;  // the same for the two ends of a virtual device
    bool arrived = false;
    bool muted = false;
    float volume = 1;       // of its loudest channel
    void* owner = nullptr;  // for the listener below

    /// Too far down to still make out speech in what it passes on.
    [[nodiscard]] bool turned_down() const { return muted || volume < 0.03F; }

    Hook hook;  // these last: they unhook before the proxy goes
    Hook volume_hook;
};

/// The metadata value is JSON: {"name":"alsa_output..."}
std::string json_name(std::string_view json) {
    const auto key = json.find("\"name\"");
    if (key == std::string_view::npos) return {};
    const auto colon = json.find(':', key);
    if (colon == std::string_view::npos) return {};
    const auto open = json.find('"', colon);
    if (open == std::string_view::npos) return {};
    const auto close = json.find('"', open + 1);
    if (close == std::string_view::npos) return {};
    return std::string(json.substr(open + 1, close - open - 1));
}

}  // namespace

// Everything below the loop is only touched on the loop thread or with the
// loop locked. Member order matters: things are destroyed bottom to top.
struct PipeWireCapture::Impl {
    AudioCallback on_audio;
    LinkCallback on_links;
    CaptureTarget target;
    const bool capture;
    std::atomic<bool> lost = false;

    std::unique_ptr<pw_thread_loop, ThreadLoopDeleter> loop;
    std::unique_ptr<pw_context, ContextDeleter> context;
    std::unique_ptr<pw_core, CoreDeleter> core;
    std::unique_ptr<pw_registry, ProxyDeleter> registry;
    std::unique_ptr<pw_metadata, ProxyDeleter> metadata;
    std::unique_ptr<pw_stream, StreamDeleter> stream;
    std::map<std::uint32_t, std::unique_ptr<pw_proxy, ProxyDeleter>> links;  // by source port
    Hook core_hook, registry_hook, metadata_hook, stream_hook;

    std::map<std::uint32_t, Node> nodes;
    std::map<std::uint32_t, Port> ports;
    std::map<std::uint32_t, Link> all_links;  // everyone's
    std::map<std::uint32_t, NodeDetails> details;
    std::uint32_t metadata_id = PW_ID_ANY;
    std::string default_sink;
    std::string default_microphone;
    int reported_links = -1;
    int sync_seq = 0;
    bool synced = false;
    bool metadata_arrived = false;

    Impl(CaptureTarget t, AudioCallback audio, LinkCallback link_cb, bool with_capture)
        : on_audio(std::move(audio)), on_links(std::move(link_cb)), target(std::move(t)), capture(with_capture) {
        init_pipewire();
        loop.reset(pw_thread_loop_new("captionear-audio", nullptr));
        if (!loop) throw Failure(TRANSLATABLE("Problem", "could not create the PipeWire thread"));
        context.reset(pw_context_new(pw_thread_loop_get_loop(loop.get()), nullptr, 0));
        if (!context) throw Failure(TRANSLATABLE("Problem", "could not create a PipeWire context"));
        if (pw_thread_loop_start(loop.get()) < 0) throw Failure(TRANSLATABLE("Problem", "could not start the PipeWire thread"));
        try {
            connect();
        } catch (...) {
            shut_down();
            throw;
        }
    }

    ~Impl() { shut_down(); }

    void shut_down() {
        // After stop() returns no callback can run, so members can go in order.
        pw_thread_loop_stop(loop.get());
        stream_hook.remove();
        metadata_hook.remove();
        registry_hook.remove();
        core_hook.remove();
        links.clear();
        details.clear();
    }

    void connect() {
        const LoopLock lock(loop.get());
        core.reset(pw_context_connect(context.get(), nullptr, 0));
        if (!core) throw Failure(TRANSLATABLE("Problem", "PipeWire isn't running or can't be reached"));

        static const pw_core_events core_events = [] {
            pw_core_events e{};
            e.version = PW_VERSION_CORE_EVENTS;
            e.done = [](void* self, std::uint32_t id, int seq) {
                auto& impl = *static_cast<Impl*>(self);
                if (id == PW_ID_CORE && seq == impl.sync_seq) {
                    impl.synced = true;
                    pw_thread_loop_signal(impl.loop.get(), false);
                }
            };
            e.error = [](void* self, std::uint32_t id, int, int res, const char*) {
                auto& impl = *static_cast<Impl*>(self);
                // Other ids are links that raced with a closing stream.
                if (id == PW_ID_CORE && res == -EPIPE) {
                    impl.lost = true;
                    pw_thread_loop_signal(impl.loop.get(), false);
                }
            };
            return e;
        }();
        pw_core_add_listener(core.get(), &core_hook.hook, &core_events, this);

        if (capture) create_stream();

        static const pw_registry_events registry_events = [] {
            pw_registry_events e{};
            e.version = PW_VERSION_REGISTRY_EVENTS;
            e.global = [](void* self, std::uint32_t id, std::uint32_t, const char* type, std::uint32_t,
                          const spa_dict* props) { static_cast<Impl*>(self)->add_global(id, type, props); };
            e.global_remove = [](void* self, std::uint32_t id) { static_cast<Impl*>(self)->remove_global(id); };
            return e;
        }();
        registry.reset(pw_core_get_registry(core.get(), PW_VERSION_REGISTRY, 0));
        if (!registry) throw Failure(TRANSLATABLE("Problem", "could not read the PipeWire registry"));
        pw_registry_add_listener(registry.get(), &registry_hook.hook, &registry_events, this);

        sync();
        if (metadata) {
            // Leaving before the metadata has arrived breaks it for every other
            // program: PipeWire 1.0 then stops telling them about changes.
            for (int i = 0; i < 10 && !metadata_arrived && !lost; ++i) pw_thread_loop_timed_wait(loop.get(), 1);
            sync();
        }
    }

    /// Waits until PipeWire has dealt with everything so far.
    void sync() {
        synced = false;
        sync_seq = pw_core_sync(core.get(), PW_ID_CORE, 0);
        while (!synced && !lost) {
            if (pw_thread_loop_timed_wait(loop.get(), 5) != 0) throw Failure(TRANSLATABLE("Problem", "PipeWire didn't answer"));
        }
        if (lost) throw Failure(TRANSLATABLE("Problem", "PipeWire closed the connection"));
    }

    void create_stream() {
        // No autoconnect: we make the links ourselves, so the session manager
        // can never attach us to a microphone that wasn't asked for. One input port takes any number
        // of links, and PipeWire mixes and resamples them for us.
        auto* props = pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Accessibility",
            PW_KEY_NODE_NAME, "captionear", PW_KEY_NODE_DESCRIPTION, APP_NAME, PW_KEY_NODE_AUTOCONNECT, "false",
            PW_KEY_STREAM_CAPTURE_SINK, target.kind == CaptureTarget::Kind::microphone ? "false" : "true", PW_KEY_NODE_LATENCY, "1024/48000", nullptr);
        stream.reset(pw_stream_new(core.get(), APP_NAME, props));
        if (!stream) throw Failure(TRANSLATABLE("Problem", "could not create the capture stream"));

        static const pw_stream_events stream_events = [] {
            pw_stream_events e{};
            e.version = PW_VERSION_STREAM_EVENTS;
            e.process = [](void* self) { static_cast<Impl*>(self)->process(); };
            return e;
        }();
        pw_stream_add_listener(stream.get(), &stream_hook.hook, &stream_events, this);

        std::array<std::uint8_t, 1024> storage;
        spa_pod_builder builder;
        spa_pod_builder_init(&builder, storage.data(), storage.size());
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = kSampleRate;
        info.channels = 1;
        info.position[0] = SPA_AUDIO_CHANNEL_MONO;
        const spa_pod* params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};
        // Without RT_PROCESS, process() runs on our loop thread, where taking
        // a lock or allocating can't cause audible glitches in other apps.
        const int result = pw_stream_connect(stream.get(), PW_DIRECTION_INPUT, PW_ID_ANY,
                                             PW_STREAM_FLAG_MAP_BUFFERS, params, 1);
        if (result < 0) throw Failure(TRANSLATABLE("Problem", "could not open the capture stream"), spa_strerror(result));
    }

    void process() {
        while (pw_buffer* buffer = pw_stream_dequeue_buffer(stream.get())) {
            const spa_data& data = buffer->buffer->datas[0];
            if (data.data && data.chunk) {
                const auto offset = std::min(data.chunk->offset, data.maxsize);
                const auto size = std::min(data.chunk->size, data.maxsize - offset);
                const auto* samples =
                    reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(data.data) + offset);
                if (size >= sizeof(float) && on_audio) on_audio({samples, size / sizeof(float)});
            }
            pw_stream_queue_buffer(stream.get(), buffer);
        }
    }

    void add_global(std::uint32_t id, std::string_view type, const spa_dict* props) {
        if (type == PW_TYPE_INTERFACE_Node) {
            const auto media_class = prop(props, PW_KEY_MEDIA_CLASS);
            if (capture && target.kind == CaptureTarget::Kind::system && media_class.find("Audio") != std::string_view::npos)
                bind_details(id);
            Node node;
            if (media_class == "Stream/Output/Audio") node.kind = Node::Kind::app;
            else if (media_class == "Audio/Sink" || media_class == "Audio/Duplex") node.kind = Node::Kind::sink;
            else if (media_class == "Audio/Source" || media_class == "Audio/Source/Virtual") node.kind = Node::Kind::microphone;
            else return;
            node.node_name = prop(props, PW_KEY_NODE_NAME);
            // Not all of them have one: native PipeWire clients may only set node.name.
            node.name = prop(props, node.kind == Node::Kind::app ? PW_KEY_APP_NAME : PW_KEY_NODE_DESCRIPTION);
            if (node.name.empty()) node.name = node.node_name;
            nodes[id] = std::move(node);
        } else if (type == PW_TYPE_INTERFACE_Port) {
            ports[id] = {prop_id(props, PW_KEY_NODE_ID), prop(props, PW_KEY_PORT_DIRECTION) == "out",
                         prop(props, PW_KEY_PORT_MONITOR) == "true"};
        } else if (type == PW_TYPE_INTERFACE_Link) {
            all_links[id] = {prop_id(props, PW_KEY_LINK_OUTPUT_NODE), prop_id(props, PW_KEY_LINK_INPUT_NODE),
                             prop_id(props, PW_KEY_LINK_OUTPUT_PORT)};
        } else if (capture && type == PW_TYPE_INTERFACE_Metadata && prop(props, PW_KEY_METADATA_NAME) == "default") {
            bind_metadata(id);
        } else {
            return;
        }
        update_links();
    }

    void remove_global(std::uint32_t id) {
        nodes.erase(id);
        ports.erase(id);
        all_links.erase(id);
        details.erase(id);
        if (id == metadata_id) {
            metadata_hook.remove();
            metadata.reset();
            metadata_id = PW_ID_ANY;
        }
        update_links();
    }

    void bind_metadata(std::uint32_t id) {
        metadata_hook.remove();
        metadata.reset(static_cast<pw_metadata*>(
            pw_registry_bind(registry.get(), id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0)));
        if (!metadata) return;
        metadata_id = id;
        static const pw_metadata_events metadata_events = [] {
            pw_metadata_events e{};
            e.version = PW_VERSION_METADATA_EVENTS;
            e.property = [](void* self, std::uint32_t, const char* key, const char*, const char* value) {
                auto& impl = *static_cast<Impl*>(self);
                impl.metadata_arrived = true;
                pw_thread_loop_signal(impl.loop.get(), false);
                const auto changed = key ? std::string_view(key) : std::string_view();
                if (changed != "default.audio.sink" && changed != "default.audio.source") return 0;
                (changed == "default.audio.sink" ? impl.default_sink : impl.default_microphone) =
                    value ? json_name(value) : std::string();
                impl.update_links();
                return 0;
            };
            return e;
        }();
        pw_metadata_add_listener(metadata.get(), &metadata_hook.hook, &metadata_events, this);
    }

    void bind_details(std::uint32_t id) {
        auto& entry = details[id];
        entry.proxy.reset(static_cast<pw_node*>(
            pw_registry_bind(registry.get(), id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0)));
        if (!entry.proxy) return;
        static const pw_node_events node_events = [] {
            pw_node_events e{};
            e.version = PW_VERSION_NODE_EVENTS;
            e.info = [](void* self, const pw_node_info* info) {
                auto& impl = *static_cast<Impl*>(self);
                const auto found = impl.details.find(info->id);
                if (found == impl.details.end() || !(info->change_mask & PW_NODE_CHANGE_MASK_PROPS)) return;
                found->second.link_group = prop(info->props, PW_KEY_NODE_LINK_GROUP);
                if (!std::exchange(found->second.arrived, true)) impl.update_links();
            };
            return e;
        }();
        pw_node_add_listener(entry.proxy.get(), &entry.hook.hook, &node_events, this);

        // This event doesn't say which node it is about, so it gets a listener per node.
        static const pw_node_events volume_events = [] {
            pw_node_events e{};
            e.version = PW_VERSION_NODE_EVENTS;
            e.param = [](void* data, int, std::uint32_t, std::uint32_t, std::uint32_t, const spa_pod* props) {
                auto& node = *static_cast<NodeDetails*>(data);
                if (!props || !node.owner) return;
                const bool before = node.turned_down();
                bool muted = node.muted;
                const spa_pod* volumes = nullptr;
                spa_pod_parse_object(props, SPA_TYPE_OBJECT_Props, nullptr, SPA_PROP_mute, SPA_POD_OPT_Bool(&muted),
                                     SPA_PROP_channelVolumes, SPA_POD_OPT_Pod(&volumes));
                node.muted = muted;
                std::array<float, SPA_AUDIO_MAX_CHANNELS> channels{};
                if (volumes) {
                    const auto count = spa_pod_copy_array(volumes, SPA_TYPE_Float, channels.data(), channels.size());
                    if (count > 0) node.volume = *std::max_element(channels.begin(), channels.begin() + count);
                }
                if (node.turned_down() != before) static_cast<Impl*>(node.owner)->update_links();
            };
            return e;
        }();
        entry.owner = this;
        pw_node_add_listener(entry.proxy.get(), &entry.volume_hook.hook, &volume_events, &entry);
        std::array<std::uint32_t, 1> wanted_params{SPA_PARAM_Props};
        pw_node_subscribe_params(entry.proxy.get(), wanted_params.data(), wanted_params.size());
    }

    /// The other ends of a virtual device, such as an equaliser. There are no
    /// links inside it: it hands on the sound itself. While it's turned down
    /// hardly anything comes out, so then it counts as the end of the road, and
    /// its sound is taken from before that.
    [[nodiscard]] std::vector<std::uint32_t> inside_device(std::uint32_t id) const {
        std::vector<std::uint32_t> ends;
        const auto found = details.find(id);
        if (found == details.end() || found->second.link_group.empty()) return ends;
        for (const auto& [other, entry] : details) {
            if (other == id || entry.link_group != found->second.link_group) continue;
            if (!entry.turned_down() && !found->second.turned_down()) ends.push_back(other);
        }
        return ends;
    }

    [[nodiscard]] bool is_fed(std::uint32_t id) const {
        return std::ranges::any_of(all_links, [&](const auto& link) { return link.second.to == id; });
    }

    /// The nodes that sound from this one ends up in, except itself.
    [[nodiscard]] std::set<std::uint32_t> downstream(std::uint32_t start) const {
        std::set<std::uint32_t> reached;
        std::vector<std::uint32_t> todo{start};
        const auto reach = [&](std::uint32_t id) {
            if (id != start && reached.insert(id).second) todo.push_back(id);
        };
        while (!todo.empty()) {
            const auto id = todo.back();
            todo.pop_back();
            for (const auto& [_, link] : all_links) {
                if (link.from == id) reach(link.to);
            }
            for (const auto other : inside_device(id)) reach(other);
        }
        return reached;
    }

    /// A place to listen: some ports of a node, and the ports where the sound
    /// that comes by there starts, usually those of apps.
    struct Spot {
        std::set<std::uint32_t> ports;
        std::set<std::uint32_t> origins;
    };

    /// The ports that together carry everything that is played, each sound once.
    /// Usually those of the outputs: the default one, and others while something
    /// is connected to them. A virtual output passes its sound on to real ones,
    /// possibly with a delay, so we listen to those: captions shouldn't be early.
    [[nodiscard]] std::set<std::uint32_t> system_ports() const {
        std::map<std::uint32_t, std::set<std::uint32_t>> sinks;  // and where their sound goes
        std::uint32_t main = PW_ID_ANY;
        for (const auto& [id, node] : nodes) {
            if (node.kind != Node::Kind::sink) continue;
            const bool is_default = !default_sink.empty() && node.node_name == default_sink;
            if (is_default) main = id;
            const auto known = details.find(id);
            const bool used = known != details.end() && known->second.arrived && is_fed(id);
            if (is_default || used) sinks[id] = downstream(id);
        }

        const auto origins = origins_by_node();
        std::map<std::uint32_t, Spot> spots;  // by node
        for (const auto& [id, reached] : sinks) {
            const bool passed_on = std::ranges::any_of(
                sinks, [&](const auto& other) { return reached.contains(other.first) && !other.second.contains(id); });
            if (!passed_on) spots[id] = {{}, origins_at(id, origins)};
        }
        for (const auto& [id, port] : ports) {
            if (const auto spot = spots.find(port.node); spot != spots.end() && port.output && port.monitor)
                spot->second.ports.insert(id);
        }

        // Where two of them have some sound in common, look one step back, until
        // each sound comes by only one of them.
        std::set<std::uint32_t> been;
        while (true) {
            drop_repeats(spots, main);
            const auto is_shared = [&](const auto& spot) {
                return !starts_here(spot.first) && std::ranges::any_of(spots, [&](const auto& other) {
                    return other.first != spot.first && std::ranges::any_of(spot.second.origins, [&](std::uint32_t origin) {
                        return other.second.origins.contains(origin);
                    });
                });
            };
            auto shared = std::ranges::find_if(spots, [&](const auto& spot) { return spot.first != main && is_shared(spot); });
            if (shared == spots.end()) shared = std::ranges::find_if(spots, is_shared);
            if (shared == spots.end()) break;
            const auto id = shared->first;
            spots.erase(shared);
            been.insert(id);
            auto entrances = inside_device(id);
            entrances.push_back(id);
            for (const auto& [_, link] : all_links) {
                if (std::ranges::find(entrances, link.to) == entrances.end() || been.contains(link.from)) continue;
                auto& spot = spots[link.from];
                spot.ports.insert(link.from_port);
                if (starts_here(link.from)) spot.origins.insert(link.from_port);
                else spot.origins = origins_at(link.from, origins);
            }
        }
        std::set<std::uint32_t> result;
        for (const auto& [_, spot] : spots) result.insert(spot.ports.begin(), spot.ports.end());
        return result;
    }

    /// Leaves out the spots where nothing comes by that can't be heard at
    /// another. Of two that are the same, the main output stays.
    static void drop_repeats(std::map<std::uint32_t, Spot>& spots, std::uint32_t main) {
        for (auto spot = spots.begin(); spot != spots.end();) {
            const auto& [id, here] = *spot;
            const bool repeats = !here.origins.empty() && std::ranges::any_of(spots, [&](const auto& other) {
                if (other.first == id || !std::ranges::includes(other.second.origins, here.origins)) return false;
                return other.second.origins.size() > here.origins.size() || other.first == main ||
                       (id != main && other.first < id);
            });
            spot = repeats ? spots.erase(spot) : std::next(spot);
        }
    }

    /// Whether sound starts at this node, rather than being passed on by it.
    [[nodiscard]] bool starts_here(std::uint32_t id) const {
        return !is_fed(id) && std::ranges::none_of(inside_device(id), [&](std::uint32_t other) { return is_fed(other); });
    }

    using Origins = std::map<std::uint32_t, std::set<std::uint32_t>>;

    /// For each node, the ports where the sound that reaches it starts.
    [[nodiscard]] Origins origins_by_node() const {
        Origins result;
        for (const auto& [_, link] : all_links) {
            if (!starts_here(link.from)) continue;
            result[link.to].insert(link.from_port);
            for (const auto id : downstream(link.to)) result[id].insert(link.from_port);
        }
        return result;
    }

    [[nodiscard]] static std::set<std::uint32_t> origins_at(std::uint32_t id, const Origins& origins) {
        const auto found = origins.find(id);
        return found == origins.end() ? std::set<std::uint32_t>() : found->second;
    }

    [[nodiscard]] bool wanted(const Node& node) const {
        switch (target.kind) {
            case CaptureTarget::Kind::system: return false;  // see system_ports()
            case CaptureTarget::Kind::app:
                return node.kind == Node::Kind::app && equals_ignoring_case(node.name, target.name);
            case CaptureTarget::Kind::microphone: {
                const auto& name = target.name.empty() ? default_microphone : target.name;
                return node.kind == Node::Kind::microphone && !name.empty() && node.node_name == name;
            }
        }
        return false;
    }

    /// Makes the links match the target. Safe to call at any time.
    void update_links() {
        if (!stream) return;
        const auto own_node = pw_stream_get_node_id(stream.get());
        const auto input = std::ranges::find_if(
            ports, [&](const auto& entry) { return entry.second.node == own_node && !entry.second.output; });
        if (own_node == PW_ID_ANY || input == ports.end()) return;

        const bool system = target.kind == CaptureTarget::Kind::system;
        const auto playing = system ? system_ports() : std::set<std::uint32_t>();
        std::set<std::uint32_t> linked_nodes;
        std::set<std::uint32_t> wanted_ports;
        for (const auto& [id, port] : ports) {
            const auto node = nodes.find(port.node);
            if (system ? playing.contains(id) : port.output && node != nodes.end() && wanted(node->second)) {
                wanted_ports.insert(id);
                linked_nodes.insert(port.node);
            }
        }
        std::erase_if(links, [&](const auto& link) { return !wanted_ports.contains(link.first); });
        for (const auto port : wanted_ports) {
            if (!links.contains(port)) link(port, input->first, own_node);
        }

        if (const int count = static_cast<int>(linked_nodes.size()); count != reported_links) {
            reported_links = count;
            if (on_links) on_links(count);
        }
    }

    void link(std::uint32_t source, std::uint32_t input, std::uint32_t own_node) {
        const auto source_id = std::to_string(source);
        const auto source_node = std::to_string(ports.at(source).node);
        const auto input_id = std::to_string(input);
        const auto input_node = std::to_string(own_node);
        // Passive: we listen while the app plays but don't keep the sound
        // device awake. Only a microphone has to wake up for us. The link
        // disappears with our connection.
        const char* passive = target.kind == CaptureTarget::Kind::microphone ? "false" : "true";
        const std::array items{
            spa_dict_item{PW_KEY_LINK_OUTPUT_NODE, source_node.c_str()},
            spa_dict_item{PW_KEY_LINK_OUTPUT_PORT, source_id.c_str()},
            spa_dict_item{PW_KEY_LINK_INPUT_NODE, input_node.c_str()},
            spa_dict_item{PW_KEY_LINK_INPUT_PORT, input_id.c_str()},
            spa_dict_item{PW_KEY_LINK_PASSIVE, passive},
            spa_dict_item{PW_KEY_OBJECT_LINGER, "false"},
        };
        const spa_dict dict{0, static_cast<std::uint32_t>(items.size()), items.data()};
        if (auto* proxy = static_cast<pw_proxy*>(pw_core_create_object(
                core.get(), "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK, &dict, 0))) {
            links[source].reset(proxy);
        }
    }
};

PipeWireCapture::PipeWireCapture(CaptureTarget target, AudioCallback on_audio, LinkCallback on_links)
    : impl_(std::make_unique<Impl>(std::move(target), std::move(on_audio), std::move(on_links), true)) {}

PipeWireCapture::~PipeWireCapture() = default;

bool PipeWireCapture::disconnected() const { return impl_->lost; }

Sources PipeWireCapture::list_sources() {
    const Impl impl({}, {}, {}, false);
    const LoopLock lock(impl.loop.get());
    std::map<std::string, int> counts;
    Sources sources;
    for (const auto& [id, node] : impl.nodes) {
        if (node.kind == Node::Kind::app) ++counts[node.name];
        else if (node.kind == Node::Kind::microphone) sources.microphones.push_back({node.node_name, node.name});
    }
    for (auto& [name, streams] : counts) sources.apps.push_back({name, streams});
    std::ranges::sort(sources.microphones, {}, &MicrophoneInfo::label);
    return sources;
}

}  // namespace captionear
