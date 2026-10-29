#include "interrupts.hpp"

#include "guest_calls.hpp"

#include "psprecomp/common.hpp"

#include <cstdlib>
#include <iostream>
#include <map>
#include <unordered_set>
#include <vector>

namespace psphost {
namespace {

struct SubInterruptRecord {
    std::uint32_t handler{};
    std::uint32_t argument{};
    bool enabled{};
    bool occurred{};
};
// Ordered by (interrupt, sub) so handlers run in sub-number order.
std::map<std::uint64_t, SubInterruptRecord> sub_interrupts;
// Threads whose vblank handlers already ran for the vblank-wait call they're re-entering.
std::unordered_set<std::int32_t> vblank_delivered;

std::uint64_t key(std::uint32_t interrupt_number, std::uint32_t sub_number) {
    return (static_cast<std::uint64_t>(interrupt_number) << 32u) | sub_number;
}

bool diag_enabled() {
    static const bool enabled = std::getenv("PSPRECOMP_GE_DIAG") != nullptr ||
                                std::getenv("PSPRECOMP_THREAD_DIAG") != nullptr;
    return enabled;
}

} // namespace

void install_interrupts(psprecomp::Runtime &runtime) {
    sub_interrupts.clear();
    vblank_delivered.clear();
    install_guest_calls(runtime);
    runtime.register_hle("InterruptManager", 0xCA04A2B9u,   // sceKernelRegisterSubIntrHandler
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t interrupt_number = ctx.gpr[4u];
            const std::uint32_t sub_number = ctx.gpr[5u];
            const std::uint32_t handler = ctx.gpr[6u];
            const std::uint32_t argument = ctx.gpr[7u];
            if (interrupt_number >= 67u || handler == 0u) { ctx.set_gpr(2u, 0x80020064u); return; }
            const std::uint64_t k = key(interrupt_number, sub_number);
            if (sub_interrupts.contains(k)) { ctx.set_gpr(2u, 0x80020067u); return; }   // already present
            sub_interrupts.emplace(k, SubInterruptRecord{handler, argument, false, false});
            if (diag_enabled())
                std::cerr << "[intr] register int=" << interrupt_number << " sub=" << sub_number
                          << " handler=" << psprecomp::hex32(handler) << " arg=" << psprecomp::hex32(argument) << "\n";
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0xD61E6961u,   // sceKernelReleaseSubIntrHandler
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ctx.set_gpr(2u, sub_interrupts.erase(key(ctx.gpr[4u], ctx.gpr[5u])) == 1u ? 0u : 0x80020068u);
        });
    runtime.register_hle("InterruptManager", 0xFB8E22ECu,   // sceKernelEnableSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = true;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x8A389411u,   // sceKernelDisableSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = false;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x5CB5A78Bu,   // sceKernelSuspendSubIntr
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            if (ctx.gpr[6u] != 0u) {
                if (!rt.memory().contains(ctx.gpr[6u], 4u)) { ctx.set_gpr(2u, 0x800200D3u); return; }
                rt.memory().store32(ctx.gpr[6u], found->second.enabled ? 1u : 0u);
            }
            found->second.enabled = false;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x7860E0DCu,   // sceKernelResumeSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = ctx.gpr[6u] != 0u;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0xFC4374B8u,   // sceKernelIsSubInterruptOccurred
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            ctx.set_gpr(2u, found != sub_interrupts.end() && found->second.occurred ? 1u : 0u);
        });
}

bool deliver_vblank_interrupt(psprecomp::AllegrexContext &ctx) {
    const std::int32_t uid = psprecomp::runtime_thread_uid();
    if (vblank_delivered.erase(uid) != 0u) return false;   // second entry: handlers already ran
    std::vector<GuestCall> calls;
    for (auto &[k, record] : sub_interrupts) {
        if ((k >> 32u) != kVblankInterrupt || !record.enabled) continue;
        record.occurred = true;
        // A sub-interrupt handler is called as handler(sub_number, argument).
        calls.push_back(GuestCall{record.handler, static_cast<std::uint32_t>(k & 0xFFFFFFFFu), record.argument, 0u});
    }
    if (calls.empty()) return false;
    vblank_delivered.insert(uid);
    // Resume at the same import (ctx.pc is still the import wrapper's address),
    // so the vblank-wait HLE runs again and does the wait.
    const psprecomp::AllegrexContext resume = ctx;
    run_guest_calls(ctx, resume, std::move(calls));
    return true;
}

} // namespace psphost
