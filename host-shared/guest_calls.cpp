#include "guest_calls.hpp"
#include "state_io.hpp"

#include "psprecomp/common.hpp"

#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <utility>

namespace psphost {
namespace {

constexpr std::uint32_t kReturnAddress = 0x00000004u;

struct Chain {
    psprecomp::AllegrexContext resume{};
    std::vector<GuestCall> calls;
    std::size_t next{};
};
std::unordered_map<std::int32_t, Chain> chains;
std::uint64_t calls_run{};

bool diag_enabled() {
    static const bool enabled = std::getenv("PSPRECOMP_GE_DIAG") != nullptr ||
                                std::getenv("PSPRECOMP_THREAD_DIAG") != nullptr;
    return enabled;
}

bool start_next(psprecomp::AllegrexContext &ctx) {
    const auto found = chains.find(psprecomp::runtime_thread_uid());
    if (found == chains.end()) return false;
    Chain &chain = found->second;
    if (chain.next >= chain.calls.size()) {
        ctx = chain.resume;
        chains.erase(found);
        return true;
    }
    const GuestCall call = chain.calls[chain.next++];
    ctx = chain.resume;
    ctx.set_gpr(4, call.a0);
    ctx.set_gpr(5, call.a1);
    ctx.set_gpr(6, call.a2);
    ctx.set_gpr(31, kReturnAddress);
    ctx.pc = call.function;
    ++calls_run;
    if (diag_enabled())
        std::cerr << "[guest-call] uid=" << psprecomp::runtime_thread_uid()
                  << " function=" << psprecomp::hex32(call.function) << " a0=" << psprecomp::hex32(call.a0)
                  << " a1=" << psprecomp::hex32(call.a1) << " a2=" << psprecomp::hex32(call.a2) << "\n";
    return true;
}

void return_trampoline(psprecomp::Runtime &runtime, psprecomp::AllegrexContext &ctx) {
    if (!start_next(ctx))
        runtime.stop("Guest call returned to 0x4 without a saved thread context");
}

} // namespace

void install_guest_calls(psprecomp::Runtime &runtime) {
    chains.clear();
    calls_run = 0u;
    runtime.register_function(kReturnAddress, &return_trampoline, "psp_guest_call_return");
}

void run_guest_calls(psprecomp::AllegrexContext &ctx, const psprecomp::AllegrexContext &resume,
                     std::vector<GuestCall> calls) {
    std::erase_if(calls, [](const GuestCall &call) { return call.function == 0u; });
    if (calls.empty()) { ctx = resume; return; }
    const std::int32_t uid = psprecomp::runtime_thread_uid();
    const auto active = chains.find(uid);
    if (active != chains.end()) {
        // Already inside a handler on this thread: run these after the current ones.
        active->second.calls.insert(active->second.calls.end(), calls.begin(), calls.end());
        ctx = resume;
        return;
    }
    chains[uid] = Chain{resume, std::move(calls), 0u};
    (void)start_next(ctx);
}

std::uint64_t guest_calls_run() noexcept { return calls_run; }

bool in_guest_calls() noexcept { return chains.contains(psprecomp::runtime_thread_uid()); }

// Save states (2026-11-18): in-flight interrupt/alarm/GE callback chains, per thread.
void serialize_guest_call_state(StateIO &io) {
    io.section("guest_calls");
    std::uint64_t n = chains.size();
    io(n);
    if (io.loading()) chains.clear();
    auto one = [&io](std::int32_t uid, Chain &c) {
        io(uid);
        io(c.resume);
        io(c.calls);
        std::uint64_t next = c.next;
        io(next);
        c.next = static_cast<std::size_t>(next);
    };
    if (io.loading()) {
        for (std::uint64_t i = 0; i < n; ++i) {
            std::int32_t uid{};
            io(uid);
            Chain &c = chains[uid];
            io(c.resume);
            io(c.calls);
            std::uint64_t next{};
            io(next);
            c.next = static_cast<std::size_t>(next);
        }
    } else {
        for (auto &[uid, c] : chains) one(uid, c);
    }
}

} // namespace psphost
