// Differential libFuzzer target: drives tinykv::HashTable and a
// std::unordered_map model with the same operation stream (set, delete,
// lookup with lazy expiry, expire, update, active expiry, clock jumps,
// clear) and checks they agree after every step. Keys come from a small
// alphabet so collisions, tombstone reuse and rehashing are exercised.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>

#include "hashtable.h"

namespace {

struct ModelValue {
    std::string val;
    uint64_t expire_at_ms; // 0 = never
};

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "fuzz_hashtable divergence: %s\n", what);
    std::abort();
}

class Input {
public:
    Input(const uint8_t* d, size_t n) : d_(d), n_(n) {}
    bool empty() const { return i_ >= n_; }
    uint8_t byte() { return i_ < n_ ? d_[i_++] : 0; }
    std::string key() { return "k" + std::to_string(byte() % 48); }
    std::string value() {
        // Up to ~5 KB so values cross every slab size class (16 B .. 4 KB)
        // and beyond it.
        size_t len = static_cast<size_t>(byte()) * 20u + byte() % 20u;
        return std::string(len, static_cast<char>('a' + byte() % 26));
    }

private:
    const uint8_t* d_;
    size_t n_;
    size_t i_ = 0;
};

bool live(const ModelValue& m, uint64_t now) { return m.expire_at_ms == 0 || m.expire_at_ms > now; }

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Input in(data, size);
    tinykv::HashTable table(1 + in.byte() % 32);
    std::unordered_map<std::string, ModelValue> model;
    uint64_t now = 1000;

    while (!in.empty()) {
        switch (in.byte() % 9) {
        case 0: { // SET with optional expiry
            std::string k = in.key(), v = in.value();
            uint8_t e = in.byte();
            uint64_t exp = e % 3 == 0 ? now + e : 0;
            table.set(k, v, exp);
            model[k] = {v, exp};
            break;
        }
        case 1: { // DEL
            std::string k = in.key();
            auto it = model.find(k);
            // A DEL of an expired-but-not-yet-evicted key still removes it.
            bool expected = it != model.end();
            if (table.del(k) != expected) fail("del result");
            if (it != model.end()) model.erase(it);
            break;
        }
        case 2: { // GET with lazy expiry
            std::string k = in.key();
            const tinykv::Entry* e = table.lookup(k, now);
            auto it = model.find(k);
            if (it != model.end() && !live(it->second, now)) {
                model.erase(it);
                it = model.end();
            }
            if ((e != nullptr) != (it != model.end())) fail("lookup presence");
            if (e != nullptr && e->val_view() != it->second.val) fail("lookup value");
            break;
        }
        case 3: { // EXPIRE
            std::string k = in.key();
            uint64_t exp = now + in.byte();
            auto it = model.find(k);
            bool ok = it != model.end() && live(it->second, now);
            if (table.set_expire(k, exp, now) != ok) fail("set_expire result");
            // An expiry that is already due deletes the key at once (like
            // Redis EXPIRE with a time in the past).
            if (ok && exp <= now) model.erase(it);
            else if (ok) it->second.expire_at_ms = exp;
            else if (it != model.end()) model.erase(it); // lookup evicted it lazily
            break;
        }
        case 4: { // value update keeps the TTL (INCR path)
            std::string k = in.key(), v = in.value();
            auto it = model.find(k);
            bool ok = table.update_value(k, v);
            if (ok != (it != model.end())) fail("update_value result");
            if (ok) it->second.val = v;
            break;
        }
        case 5: // advance the clock
            now += in.byte();
            break;
        case 6: { // active expiry never removes a live key
            table.active_expire_step(now, 1 + in.byte() % 40);
            for (auto it = model.begin(); it != model.end();) {
                bool present = table.get(it->first) != nullptr;
                if (!present && live(it->second, now)) fail("active expiry evicted a live key");
                if (!present) it = model.erase(it);
                else ++it;
            }
            break;
        }
        case 7:
            if (in.byte() % 16 == 0) {
                table.clear();
                model.clear();
            }
            break;
        default: { // EXISTS without side effects
            std::string k = in.key();
            if (table.exists(k) != (model.count(k) == 1)) fail("exists");
            break;
        }
        }
        if (table.size() != model.size()) fail("size");
        if (table.size() + table.tombstones() > table.capacity()) fail("accounting");
    }
    for (const auto& [k, m] : model) {
        const tinykv::Entry* e = table.get(k);
        if (e == nullptr || e->val_view() != m.val || e->expire_at_ms != m.expire_at_ms) fail("final state");
    }
    return 0;
}
