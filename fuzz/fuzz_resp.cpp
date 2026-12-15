// libFuzzer target for the RESP2 parser.
//
// Beyond "does not crash under ASan/UBSan", it checks the properties the
// server relies on when it feeds the parser whatever bytes a read() returned:
//
//  1. Progress: kOk consumes at least one byte and never more than given.
//  2. Determinism: parsing the same bytes twice gives the same answer.
//  3. Chunking does not matter: if a buffer parses to kOk consuming n bytes,
//     every strict prefix of those n bytes parses to kIncomplete. Otherwise a
//     command split across two TCP segments could be executed early, with
//     different arguments, or rejected.
//  4. Round trip: re-encoding the parsed arguments as a RESP array parses
//     back to exactly the same arguments.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "resp.h"

using tinykv::Command;
using tinykv::ParseStatus;

namespace {

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "fuzz_resp invariant violated: %s\n", what);
    std::abort();
}

std::vector<uint8_t> encode(const std::vector<std::string>& args) {
    std::vector<uint8_t> out;
    tinykv::write_array_header(out, args.size());
    for (const auto& a : args) {
        tinykv::write_bulk_string(out, a);
    }
    return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    size_t used = 0;
    Command cmd;
    const ParseStatus st = tinykv::parse_resp(data, size, used, cmd);

    size_t used2 = 0;
    Command cmd2;
    if (tinykv::parse_resp(data, size, used2, cmd2) != st || used2 != used || cmd2.args != cmd.args) {
        fail("non-deterministic");
    }
    if (st != ParseStatus::kOk) {
        return 0;
    }
    if (used == 0 || used > size) {
        fail("kOk with bad bytes_consumed");
    }

    // Prefixes of a complete command must be incomplete. Checking every prefix
    // is quadratic; sample at most 64 cut points (always including used - 1).
    const size_t step = used > 64 ? used / 64 : 1;
    for (size_t cut = used - 1;; cut = cut >= step ? cut - step : 0) {
        size_t u = 0;
        Command c;
        if (tinykv::parse_resp(data, cut, u, c) != ParseStatus::kIncomplete) {
            fail("strict prefix of a complete command was not kIncomplete");
        }
        if (cut == 0) {
            break;
        }
    }

    if (!cmd.args.empty()) {
        const std::vector<uint8_t> enc = encode(cmd.args);
        size_t u = 0;
        Command c;
        if (tinykv::parse_resp(enc.data(), enc.size(), u, c) != ParseStatus::kOk || u != enc.size() ||
            c.args != cmd.args) {
            fail("re-encoded arguments did not round-trip");
        }
    }
    return 0;
}
