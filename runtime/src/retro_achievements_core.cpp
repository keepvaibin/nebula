// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_core.h"

#include "galaxy/atomic_file.h"

#include <rc_api_runtime.h>
#include <rc_client.h>

// The pinned library's own structures: to mark an achievement whose rule reads what the table does not hold.
extern "C" {
#include "../../third_party/rcheevos/src/rc_client_internal.h"
#include "../../third_party/rcheevos/src/rcheevos/rc_internal.h"
}
// Its rc_compat.h takes a C++ file for C89 off Windows, and gives these names to stand-ins only its own C89 build has.
#undef snprintf
#undef strncasecmp
#undef strcasecmp
#undef strdup

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace galaxy::retro {
namespace {

constexpr std::string_view kHost = "https://retroachievements.org/";
constexpr std::uint64_t kLoginRetry = 60'000u;
constexpr std::uint64_t kFlushRetry = 60'000u;

// The value of `name` in an application/x-www-form-urlencoded body, decoded.
std::string parameter(std::string_view body, std::string_view name) {
    while (!body.empty()) {
        const std::size_t end = body.find('&');
        const std::string_view pair = body.substr(0, end);
        body = end == std::string_view::npos ? std::string_view() : body.substr(end + 1u);
        if (pair.size() <= name.size() || pair.substr(0, name.size()) != name || pair[name.size()] != '=') continue;
        std::string out;
        const std::string_view value = pair.substr(name.size() + 1u);
        for (std::size_t i = 0u; i < value.size(); ++i) {
            const auto hex = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
            if (value[i] == '%' && i + 2u < value.size()) {
                out += static_cast<char>(hex(value[i + 1u]) * 16 + hex(value[i + 2u]));
                i += 2u;
            } else {
                out += value[i] == '+' ? ' ' : value[i];
            }
        }
        return out;
    }
    return {};
}

std::string file_part(std::string_view text) {
    std::string out;
    for (const char c : text) {
        char hex[3];
        std::snprintf(hex, sizeof(hex), "%02x", static_cast<unsigned char>(c));
        out += hex;
    }
    return out.substr(0, 128);
}

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20u) out += c;
    }
    return out + '"';
}

// Follows a memory reference of a rule over the probe image, noting a read of what is not declared and an address
// worked out from a value the game changes (an index), which the table cannot vouch for.
struct Probe {
    const MemoryImage& image;
    bool ok = true;
    std::set<std::uint32_t>* mapped;
    std::set<std::uint32_t>* unmapped;

    static std::uint32_t peek(std::uint32_t address, std::uint32_t bytes, void* ud) {
        Probe& self = *static_cast<Probe*>(ud);
        std::uint8_t buffer[4]{};
        if (bytes > 4u || self.image.read(address, buffer, bytes) != bytes) {
            self.ok = false;
            self.unmapped->insert(address);
            return 0u;
        }
        self.mapped->insert(address);
        return static_cast<std::uint32_t>(buffer[0] | (buffer[1] << 8) | (buffer[2] << 16)) |
               (static_cast<std::uint32_t>(buffer[3]) << 24);
    }

    rc_typed_value_t operand(const rc_operand_t& op) {
        rc_typed_value_t value{};
        value.type = RC_VALUE_TYPE_UNSIGNED;
        if (!rc_operand_is_memref(&op)) {
            if (op.type == RC_OPERAND_CONST) value.value.u32 = op.value.num;
            if (op.type == RC_OPERAND_FP) {
                value.type = RC_VALUE_TYPE_FLOAT;
                value.value.f32 = static_cast<float>(op.value.dbl);
            }
            return value;
        }
        value.value.u32 = memref(*op.value.memref);
        rc_transform_memref_value(&value, op.size);
        return value;
    }

    std::uint32_t memref(const rc_memref_t& reference) {
        if (reference.value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) {
            return rc_peek_value(reference.address, reference.value.size, peek, this);
        }
        const auto& modified = reinterpret_cast<const rc_modified_memref_t&>(reference);
        rc_typed_value_t parent = operand(modified.parent);
        rc_typed_value_t modifier = operand(modified.modifier);
        if (modified.modifier_type == RC_OPERATOR_INDIRECT_READ) {
            if (rc_operand_is_memref(&modified.modifier)) ok = false;
            rc_typed_value_convert(&parent, RC_VALUE_TYPE_UNSIGNED);
            rc_typed_value_convert(&modifier, RC_VALUE_TYPE_UNSIGNED);
            return rc_peek_value(parent.value.u32 + modifier.value.u32, reference.value.size, peek, this);
        }
        rc_typed_value_combine(&parent, &modifier, modified.modifier_type);
        rc_typed_value_convert(&parent, RC_VALUE_TYPE_UNSIGNED);
        return parent.value.u32;
    }

    void conditions(const rc_condset_t* set) {
        for (; set != nullptr; set = set->next) {
            for (const rc_condition_t* condition = set->conditions; condition != nullptr; condition = condition->next) {
                if (rc_operand_is_memref(&condition->operand1)) (void)operand(condition->operand1);
                if (condition->oper != RC_OPERATOR_NONE && rc_operand_is_memref(&condition->operand2)) {
                    (void)operand(condition->operand2);
                }
            }
        }
    }
};

}  // namespace

std::filesystem::path Session::queue_path(const std::filesystem::path& folder, const std::string& user) {
    std::string lower = user;
    for (char& c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return folder / ("unsent-" + file_part(lower) + ".txt");
}

std::filesystem::path Session::cache_path(const std::string& kind) const {
    std::string lower = status_.user;
    for (char& c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return folder_ / ("cache-" + kind + "-" + file_part(lower) + "-" + file_part(hash_).substr(0, 64) + ".json");
}

Session::Session(Env& env, std::filesystem::path folder, std::string disc_hash, std::string_view disc_id)
    : env_(env), folder_(std::move(folder)), hash_(std::move(disc_hash)), disc_(disc_id), alive_(std::make_shared<bool>(true)) {
    image_.set_disc(disc_);
    client_ = rc_client_create(read_memory, server_call);
    // A port may use the original game's set in casual mode only.
    rc_client_set_hardcore_enabled(client_, 0);
    rc_client_set_userdata(client_, this);
    rc_client_set_get_time_millisecs_function(client_, [](const rc_client_t* client) -> rc_clock_t {
        return static_cast<Session*>(rc_client_get_userdata(client))->env_.milliseconds();
    });
    rc_client_set_event_handler(client_, [](const rc_client_event_t* event, rc_client_t* client) {
        Session& self = *static_cast<Session*>(rc_client_get_userdata(client));
        if (event->type == RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED && event->achievement != nullptr) {
            self.unlocks_.push_back({event->achievement->id, event->achievement->title});
            self.env_.log("unlocked " + std::to_string(event->achievement->id));
        } else if (event->type == RC_CLIENT_EVENT_SERVER_ERROR && event->server_error != nullptr) {
            const int result = event->server_error->result;
            self.status_.detail = event->server_error->error_message != nullptr ? event->server_error->error_message : "";
            if (result == RC_EXPIRED_TOKEN || result == RC_INVALID_CREDENTIALS) self.status_.state = State::TokenExpired;
            self.env_.log("the server refused a request: " + self.status_.detail);
        }
    });
}

// What a request gets once the session ends: a refusal rcheevos does not try again, so it frees what it holds.
void Session::refuse(void (*callback)(const rc_api_server_response_t*, void*), void* data) {
    static const std::string kClosed = "{\"Success\":false,\"Error\":\"closed\"}";
    rc_api_server_response_t response{};
    response.http_status_code = 400;
    response.body = kClosed.c_str();
    response.body_length = kClosed.size();
    callback(&response, data);
}

Session::~Session() {
    // Every request still out is refused, then every one that waits for its next try: a day passes for them at once. The
    // unlocks among them stay in the file for the next start.
    *alive_ = false;
    rc_client_set_event_handler(client_, [](const rc_client_event_t*, rc_client_t*) {});
    std::map<std::uint64_t, Pending> left;
    left.swap(pending_);
    for (const auto& [id, pending] : left) {
        if (pending.callback != nullptr) refuse(pending.callback, pending.data);
    }
    rc_client_set_get_time_millisecs_function(client_, [](const rc_client_t* client) -> rc_clock_t {
        return static_cast<Session*>(rc_client_get_userdata(client))->env_.milliseconds() + 24ull * 3600ull * 1000ull;
    });
    rc_client_idle(client_);
    rc_client_destroy(client_);
}

bool Session::hardcore() const {
    return rc_client_get_hardcore_enabled(client_) != 0;
}

Status Session::status() const {
    Status status = status_;
    status.unsent = static_cast<unsigned>(queue_.size());
    return status;
}

bool Session::take_credentials(Credentials& out) {
    if (!credentials_new_) return false;
    out = credentials_;
    credentials_new_ = false;
    return true;
}

bool Session::take_unlock(Unlock& out) {
    if (unlocks_.empty()) return false;
    out = std::move(unlocks_.front());
    unlocks_.pop_front();
    return true;
}

void Session::login_password(const std::string& user, const std::string& password) {
    status_.state = State::SigningIn;
    status_.user = user;
    status_.detail.clear();
    token_.clear();
    (void)rc_client_begin_login_with_password(
        client_, user.c_str(), password.c_str(),
        [](int result, const char* message, rc_client_t*, void* ud) { static_cast<Session*>(ud)->on_logged_in(result, message); },
        this);
}

void Session::login_token(const std::string& user, const std::string& token) {
    status_.state = State::SigningIn;
    status_.user = user;
    status_.detail.clear();
    token_ = token;
    retry_login_at_ = 0u;
    (void)rc_client_begin_login_with_token(
        client_, user.c_str(), token.c_str(),
        [](int result, const char* message, rc_client_t*, void* ud) { static_cast<Session*>(ud)->on_logged_in(result, message); },
        this);
}

void Session::on_logged_in(int result, const char* message) {
    if (!*alive_) return;
    if (result != RC_OK) {
        status_.detail = message != nullptr ? message : "";
        status_.state = result == RC_EXPIRED_TOKEN                                     ? State::TokenExpired
                        : result == RC_INVALID_CREDENTIALS || result == RC_ACCESS_DENIED ? State::BadCredentials
                        : result == RC_NO_RESPONSE || status_.offline                    ? State::NoConnection
                                                                                         : State::ServerError;
        if (status_.state == State::NoConnection && !token_.empty()) retry_login_at_ = env_.milliseconds() + kLoginRetry;
        env_.log("sign-in failed: " + status_.detail);
        return;
    }
    if (const rc_client_user_t* user = rc_client_get_user_info(client_)) {
        const bool changed = user->username != status_.user || user->token != token_;
        status_.user = user->username;
        token_ = user->token;
        if (changed) {
            credentials_ = {user->username, user->token};
            credentials_new_ = true;
        }
    }
    load_queue();
    load_game();
}

void Session::load_game() {
    if (hash_.empty()) {
        status_.state = State::NoDiscHash;
        return;
    }
    status_.state = State::LoadingSet;
    (void)rc_client_begin_load_game(
        client_, hash_.c_str(),
        [](int result, const char* message, rc_client_t*, void* ud) { static_cast<Session*>(ud)->on_game_loaded(result, message); },
        this);
}

void Session::on_game_loaded(int result, const char* message) {
    if (!*alive_) return;
    if (result != RC_OK) {
        status_.detail = message != nullptr ? message : "";
        status_.state = result == RC_NO_GAME_LOADED                                   ? State::UnknownDisc
                        : result == RC_EXPIRED_TOKEN || result == RC_INVALID_CREDENTIALS ? State::TokenExpired
                        : result == RC_NO_RESPONSE || status_.offline                    ? State::NoConnection
                                                                                         : State::ServerError;
        if (status_.state == State::NoConnection) retry_login_at_ = env_.milliseconds() + kLoginRetry;
        env_.log("the achievement set did not load: " + status_.detail);
        return;
    }
    game_loaded_ = true;
    status_.state = State::Ready;
    apply_support();
    // Unlocks of an earlier run that wait to be sent count as made.
    for (rc_client_subset_info_t* subset = client_->game->subsets; subset != nullptr; subset = subset->next) {
        for (std::uint32_t i = 0u; i < subset->public_.num_achievements; ++i) {
            rc_client_achievement_info_t& info = subset->achievements[i];
            if (std::any_of(queue_.begin(), queue_.end(), [&](const Queued& q) { return q.id == info.public_.id; })) {
                info.public_.state = RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED;
                info.public_.unlocked |= RC_CLIENT_ACHIEVEMENT_UNLOCKED_SOFTCORE;
            }
        }
    }
    settle_ = kSettleSteps;
    flush_one();
}

void Session::apply_support() {
    const MemoryImage probe = MemoryImage::probe(disc_);
    std::set<std::uint32_t> mapped;
    std::set<std::uint32_t> unmapped;
    unsigned total = 0u;
    unsigned supported = 0u;
    for (rc_client_subset_info_t* subset = client_->game->subsets; subset != nullptr; subset = subset->next) {
        for (std::uint32_t i = 0u; i < subset->public_.num_achievements; ++i) {
            rc_client_achievement_info_t& info = subset->achievements[i];
            if (info.public_.category != RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE) continue;
            ++total;
            Probe walk{probe, info.trigger != nullptr, &mapped, &unmapped};
            if (info.trigger != nullptr) {
                walk.conditions(info.trigger->requirement);
                walk.conditions(info.trigger->alternative);
            }
            // rcheevos disables one whose fixed address it could not read; this one also follows the chains.
            if (walk.ok && info.public_.state != RC_CLIENT_ACHIEVEMENT_STATE_DISABLED) {
                ++supported;
                continue;
            }
            info.public_.state = RC_CLIENT_ACHIEVEMENT_STATE_DISABLED;
            info.public_.bucket = RC_CLIENT_ACHIEVEMENT_BUCKET_UNSUPPORTED;
            if (info.trigger != nullptr) info.trigger->state = RC_TRIGGER_STATE_DISABLED;
        }
    }
    // The set's presence text would read what is not there and is sent with each ping: a fixed line in its place.
    (void)rc_runtime_activate_richpresence(&client_->game->runtime, "Display:\nPlaying in Nebula", nullptr, 0);
    status_.total = total;
    status_.supported = supported;

    // For completing the table from one run (docs/engine/retro-memory.md).
    env_.log(std::to_string(supported) + " of " + std::to_string(total) + " achievements can be tracked");
    std::set<std::uint32_t> wanted;
    for (const rc_memref_list_t* list = &client_->game->runtime.memrefs->memrefs; list != nullptr; list = list->next) {
        for (std::uint32_t i = 0u; i < list->count; ++i) wanted.insert(list->items[i].address);
    }
    const auto write_list = [&](const char* what, const std::set<std::uint32_t>& addresses) {
        std::string line;
        unsigned on_line = 0u;
        for (const std::uint32_t address : addresses) {
            char text[12];
            std::snprintf(text, sizeof(text), " 0x%08x", address);
            line += text;
            if (++on_line == 8u) {
                env_.log(what + line);
                line.clear();
                on_line = 0u;
            }
        }
        if (on_line != 0u) env_.log(what + line);
    };
    std::set<std::uint32_t> fixed_missing;
    for (const std::uint32_t address : wanted) {
        std::uint8_t byte = 0u;
        if (probe.read(address, &byte, 1u) != 1u) fixed_missing.insert(address);
    }
    write_list("fixed addresses the set asks for:", wanted);
    write_list("fixed addresses not mapped:", fixed_missing);
    write_list("addresses of chains mapped:", mapped);
    write_list("addresses of chains not mapped:", unmapped);
}

std::uint32_t Session::read_memory(std::uint32_t address, std::uint8_t* out, std::uint32_t bytes, rc_client_t* client) {
    Session& self = *static_cast<Session*>(rc_client_get_userdata(client));
    // While the set loads, rcheevos only asks which fixed addresses exist at all.
    if (!self.game_loaded_) {
        static const MemoryImage everything = MemoryImage::probe("RMGE01");
        static const MemoryImage nothing;
        return (self.disc_ == "RMGE01" ? everything : nothing).read(address, out, bytes);
    }
    return self.image_.read(address, out, bytes);
}

void Session::server_call(const rc_api_request_t* request, void (*callback)(const rc_api_server_response_t*, void*),
                          void* data, rc_client_t* client) {
    Session& self = *static_cast<Session*>(rc_client_get_userdata(client));
    if (!*self.alive_) {
        refuse(callback, data);
        return;
    }
    HttpRequest out;
    out.id = self.next_id_++;
    out.url = request->url != nullptr ? request->url : "";
    out.body = request->post_data != nullptr ? request->post_data : "";
    out.content_type = request->content_type != nullptr ? request->content_type : "application/x-www-form-urlencoded";
    Pending pending;
    pending.kind = parameter(out.body, "r");
    if (pending.kind == "login2" && request->post_data != nullptr) {
        // The password is in the library's own buffer too: overwritten now that it is copied.
        volatile char* at = const_cast<char*>(request->post_data);
        for (std::size_t i = 0u; i < out.body.size(); ++i) at[i] = 0;
    }
    pending.callback = callback;
    pending.data = data;
    if (pending.kind == "awardachievement") {
        // On the disk before it goes out: a crash or a quit loses no unlock.
        pending.award = static_cast<std::uint32_t>(std::strtoul(parameter(out.body, "a").c_str(), nullptr, 10));
        if (pending.award != 0u) {
            self.queue_unlock(pending.award, self.hash_);
            self.in_flight_.insert(pending.award);
        }
    }
    self.pending_[out.id] = pending;
    if (out.url.rfind(kHost, 0) != 0) {
        self.complete(out.id, 0, {});
        return;
    }
    self.env_.send(std::move(out));
}

void Session::complete(std::uint64_t id, int status, const std::string& body) {
    const auto at = pending_.find(id);
    if (at == pending_.end()) return;
    const Pending pending = at->second;
    pending_.erase(at);
    status_.offline = status <= 0;
    deliver(pending, status, body);
}

void Session::deliver(const Pending& pending, int status, const std::string& body) {
    std::string answer = body;
    int code = status;
    const bool cached_kind = pending.kind == "achievementsets" || pending.kind == "startsession";
    if (status == 200 && cached_kind && body.find("\"Success\":true") != std::string::npos) {
        env_.write_file(cache_path(pending.kind), body, false);
    }
    if (status <= 0) {
        // No network: the last good set starts the session, and the token on file stands for the sign-in.
        std::string kept;
        if (cached_kind && io::read_file(cache_path(pending.kind), kept) == io::ReadResult::Found) {
            answer = kept;
            code = 200;
        } else if (pending.kind == "login2" && !token_.empty() &&
                   io::look_at_file(cache_path("achievementsets")) == io::ReadResult::Found) {
            answer = "{\"Success\":true,\"User\":" + json_string(status_.user) + ",\"Token\":" + json_string(token_) +
                     ",\"Score\":0,\"SoftcoreScore\":0,\"Messages\":0}";
            code = 200;
        }
    }
    rc_api_server_response_t response{};
    response.body = answer.c_str();
    response.body_length = answer.size();
    response.http_status_code = code > 0 ? code : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;

    if (pending.award != 0u) {
        rc_api_award_achievement_response_t award{};
        const int result = code > 0 && code < 500 && code != 429
                               ? rc_api_process_award_achievement_server_response(&award, &response)
                               : RC_NO_RESPONSE;
        rc_api_destroy_award_achievement_response(&award);
        const bool keep = result == RC_NO_RESPONSE || result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN ||
                          result == RC_ACCESS_DENIED || code <= 0 || code >= 500 || code == 429;
        if (!keep) {
            if (result != RC_OK) env_.log("the server refused unlock " + std::to_string(pending.award) + " for good");
            unqueue(pending.award);
            in_flight_.erase(pending.award);
        }
        if (result == RC_EXPIRED_TOKEN || result == RC_INVALID_CREDENTIALS) status_.state = State::TokenExpired;
        if (pending.flush) {
            flushing_ = false;
            flush_after_ = keep ? env_.milliseconds() + kFlushRetry : 0u;
            in_flight_.erase(pending.award);
        }
    }
    if (pending.callback != nullptr) pending.callback(&response, pending.data);
}

// The queue: "user <name>", then "<id> <unix time> <hash>" a line. A line that does not read is passed over.
void Session::load_queue() {
    queue_.clear();
    in_flight_.clear();
    flushing_ = false;
    std::string text;
    if (io::read_file(queue_path(folder_, status_.user), text) != io::ReadResult::Found) return;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line) && queue_.size() < kQueueMost) {
        std::istringstream fields(line);
        Queued queued;
        std::string more;
        if (!(fields >> queued.id >> queued.when >> queued.hash) || (fields >> more) || queued.id == 0u ||
            queued.when <= 0 || queued.hash.size() != 32u ||
            queued.hash.find_first_not_of("0123456789abcdef") != std::string::npos) {
            continue;
        }
        if (std::none_of(queue_.begin(), queue_.end(), [&](const Queued& q) { return q.id == queued.id; })) {
            queue_.push_back(queued);
        }
    }
}

void Session::save_queue() {
    std::string text;
    for (const Queued& queued : queue_) {
        text += std::to_string(queued.id) + ' ' + std::to_string(queued.when) + ' ' + queued.hash + '\n';
    }
    env_.write_file(queue_path(folder_, status_.user), std::move(text), queue_.empty());
}

void Session::queue_unlock(std::uint32_t id, const std::string& hash) {
    if (std::any_of(queue_.begin(), queue_.end(), [&](const Queued& q) { return q.id == id; })) return;
    if (queue_.size() >= kQueueMost) queue_.erase(queue_.begin());
    queue_.push_back({id, env_.unix_time(), hash});
    save_queue();
}

void Session::unqueue(std::uint32_t id) {
    const std::size_t before = queue_.size();
    std::erase_if(queue_, [id](const Queued& q) { return q.id == id; });
    if (queue_.size() != before) save_queue();
}

// One queued unlock of an earlier run at a time, with the time since it was made.
void Session::flush_one() {
    if (flushing_ || !game_loaded_ || status_.state != State::Ready || env_.milliseconds() < flush_after_) return;
    const auto next = std::find_if(queue_.begin(), queue_.end(), [&](const Queued& q) { return in_flight_.count(q.id) == 0u; });
    if (next == queue_.end()) return;
    rc_api_award_achievement_request_t params{};
    params.username = status_.user.c_str();
    params.api_token = token_.c_str();
    params.achievement_id = next->id;
    params.hardcore = 0u;
    params.game_hash = next->hash.c_str();
    params.seconds_since_unlock =
        static_cast<std::uint32_t>(std::clamp<std::int64_t>(env_.unix_time() - next->when, 0, 0x7fffffff));
    rc_api_request_t request{};
    if (rc_api_init_award_achievement_request(&request, &params) != RC_OK) {
        rc_api_destroy_request(&request);
        return;
    }
    flushing_ = true;
    HttpRequest out;
    out.id = next_id_++;
    out.url = request.url;
    out.body = request.post_data != nullptr ? request.post_data : "";
    out.content_type = request.content_type != nullptr ? request.content_type : "application/x-www-form-urlencoded";
    rc_api_destroy_request(&request);
    Pending pending;
    pending.kind = "awardachievement";
    pending.award = next->id;
    pending.flush = true;
    in_flight_.insert(next->id);
    pending_[out.id] = pending;
    env_.send(std::move(out));
}

unsigned Session::unsent_in(const std::filesystem::path& folder, const std::string& user) {
    std::string text;
    if (user.empty() || io::read_file(queue_path(folder, user), text) != io::ReadResult::Found) return 0u;
    return static_cast<unsigned>(std::count(text.begin(), text.end(), '\n'));
}

void Session::sign_out(bool drop_unsent) {
    if (drop_unsent && !status_.user.empty()) env_.write_file(queue_path(folder_, status_.user), {}, true);
    *alive_ = false;
    std::map<std::uint64_t, Pending> left;
    left.swap(pending_);
    for (const auto& [id, pending] : left) {
        if (pending.callback == nullptr) continue;
        rc_api_server_response_t response{};
        response.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
        response.body = "";
        pending.callback(&response, pending.data);
    }
    rc_client_logout(client_);
    *alive_ = true;
    status_ = {};
    token_.clear();
    credentials_ = {};
    credentials_new_ = false;
    queue_.clear();
    in_flight_.clear();
    unlocks_.clear();
    game_loaded_ = false;
    flushing_ = false;
    retry_login_at_ = 0u;
}

void Session::idle() {
    if (retry_login_at_ != 0u && env_.milliseconds() >= retry_login_at_) {
        retry_login_at_ = 0u;
        if (rc_client_get_user_info(client_) != nullptr) {
            load_game();
        } else if (!token_.empty()) {
            const std::string user = status_.user;
            const std::string token = token_;
            login_token(user, token);
        }
    }
    settle_ = kSettleSteps;
    rc_client_idle(client_);
    flush_one();
}

void Session::frame(const NebulaRetroState& state) {
    if (state.file_generation != generation_) {
        // Another file is in play: every rule starts over and must be seen false before it can be seen true.
        generation_ = state.file_generation;
        rc_client_reset(client_);
        settle_ = kSettleSteps;
        image_.clear();
    }
    if (state.in_play == 0u || !game_loaded_) {
        image_.clear();
        idle();
        return;
    }
    image_.update(state);
    if (settle_ != 0u) {
        --settle_;
        rc_client_idle(client_);
        flush_one();
        return;
    }
    rc_client_do_frame(client_);
    flush_one();
}

}  // namespace galaxy::retro
