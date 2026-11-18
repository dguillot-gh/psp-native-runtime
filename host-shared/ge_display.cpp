#include "ge_display.hpp"
#include "state_io.hpp"
#include "perf_stats.hpp"

#include "ge_renderer.hpp"
#include "ge_gpu_backend.hpp"
#include "framebuffer_capture.hpp"
#include "guest_calls.hpp"

#include "psprecomp/common.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Ported from profiles/vcs/host/vcs_profile.cpp (MIT, same project). Line
// numbers below refer to that file. Dropped: the async GE worker, render-trace
// and histogram diagnostics, frame-time statistics.

namespace psphost {
namespace {

using vcs::GeBoundingBoxResult;
using vcs::GeRenderStats;
using vcs::GeTransformState;

bool ge_diag_enabled() {
    static const bool enabled = std::getenv("PSPRECOMP_GE_DIAG") != nullptr;
    return enabled;
}

GeDisplayOptions g_options;
GeDisplayStats g_stats;

// --- State (vcs_profile.cpp 990-1084) -------------------------------------
std::uint32_t ge_edram_translation{};
struct GeCallbackRecord {
    std::uint32_t signal_function{};
    std::uint32_t signal_argument{};
    std::uint32_t finish_function{};
    std::uint32_t finish_argument{};
};
struct GeCallbackTable {
    std::int32_t next_uid{0};
    std::unordered_map<std::int32_t, GeCallbackRecord> callbacks;
};
GeCallbackTable ge_callback_table{};

enum class GeListState : std::uint32_t {
    None = 0u, Queued = 1u, Running = 2u, Completed = 3u, Paused = 4u, Stalled = 5u, Error = 6u,
};

struct GeStackEntry {
    std::uint32_t pc{};
    std::uint32_t offset_address{};
    std::uint32_t base_command{};
};

struct GeListRecord {
    std::uint32_t guest_id{};
    std::uint32_t start_pc{};
    std::uint32_t pc{};
    std::uint32_t stall{};
    std::int32_t callback_id{-1};
    std::uint32_t context_address{};
    std::uint32_t stack_address{};
    std::uint32_t stack_capacity{32u};
    GeListState state{GeListState::None};
    std::uint8_t signal_behavior{};
    std::uint16_t callback_token{};
    std::vector<GeStackEntry> stack;
    std::uint64_t executed_commands{};

    // sceGeListEnQueue may supply a context buffer: the GE saves the global
    // state before the list and restores it when the list completes.
    bool has_saved_context{};
    std::array<std::uint32_t, 256> saved_commands{};
    GeTransformState saved_transform{};
    std::uint32_t saved_offset_address{};
    std::uint32_t saved_vertex_address{};
    std::uint32_t saved_index_address{};
    bool saved_bounding_box_result{};
};

struct GeState {
    std::array<std::uint32_t, 256> commands{};
    GeTransformState transform{};
    std::uint32_t offset_address{};
    std::uint32_t vertex_address{};
    std::uint32_t index_address{};
    bool bounding_box_result{};
};

struct GeListTable {
    std::uint32_t next_raw_id{};
    std::unordered_map<std::uint32_t, GeListRecord> lists;
    std::vector<std::uint32_t> queue;
};

using GuestCallbackInvocation = GuestCall;

GeState ge_state{};
// Revisions let the renderer reuse decoded draw/lighting/camera state between
// draws (see the comments at vcs_profile.cpp 1070-1083).
std::uint64_t ge_draw_state_revision = 1u;
std::uint64_t ge_lighting_state_revision = 1u;
std::uint64_t ge_camera_state_revision = 1u;
GeListTable ge_list_table{};

// --- Constants (3222-3275) --------------------------------------------------
constexpr std::uint32_t kGeListIdMagic = 0x35000000u;
constexpr std::uint32_t kGeCommandNop = 0x00u;
constexpr std::uint32_t kGeCommandVertexAddress = 0x01u;
constexpr std::uint32_t kGeCommandIndexAddress = 0x02u;
constexpr std::uint32_t kGeCommandPrimitive = 0x04u;
constexpr std::uint32_t kGeCommandBoundingBox = 0x07u;
constexpr std::uint32_t kGeCommandJump = 0x08u;
constexpr std::uint32_t kGeCommandBoundingBoxJump = 0x09u;
constexpr std::uint32_t kGeCommandCall = 0x0Au;
constexpr std::uint32_t kGeCommandReturn = 0x0Bu;
constexpr std::uint32_t kGeCommandEnd = 0x0Cu;
constexpr std::uint32_t kGeCommandSignal = 0x0Eu;
constexpr std::uint32_t kGeCommandFinish = 0x0Fu;
constexpr std::uint32_t kGeCommandBase = 0x10u;
constexpr std::uint32_t kGeCommandOffsetAddress = 0x13u;
constexpr std::uint32_t kGeCommandOrigin = 0x14u;

constexpr std::uint8_t kGeSignalHandlerSuspend = 0x01u;
constexpr std::uint8_t kGeSignalHandlerContinue = 0x02u;
constexpr std::uint8_t kGeSignalHandlerPause = 0x03u;
constexpr std::uint8_t kGeSignalSync = 0x08u;
constexpr std::uint8_t kGeSignalJump = 0x10u;
constexpr std::uint8_t kGeSignalCall = 0x11u;
constexpr std::uint8_t kGeSignalReturn = 0x12u;
constexpr std::uint8_t kGeSignalRelativeJump = 0x13u;
constexpr std::uint8_t kGeSignalRelativeCall = 0x14u;
constexpr std::uint8_t kGeSignalOriginJump = 0x15u;
constexpr std::uint8_t kGeSignalOriginCall = 0x16u;

// GeGpuDrawDescriptor only depends on these registers (3242-3261).
constexpr bool ge_command_affects_gpu_draw_descriptor(std::uint32_t command) noexcept {
    if (command >= 0xA0u && command <= 0xAFu) return true; // texture addresses/strides
    if (command >= 0xB8u && command <= 0xBFu) return true; // texture sizes
    switch (command) {
    case 0x12u:
    case 0x1Eu: case 0x1Fu:
    case 0x21u: case 0x22u: case 0x23u:
    case 0x9Cu: case 0x9Du:
    case 0xB0u: case 0xB1u:
    case 0xC2u: case 0xC3u: case 0xC5u: case 0xC6u: case 0xC7u:
    case 0xC8u: case 0xC9u: case 0xCAu:
    case 0xCDu: case 0xCEu: case 0xCFu: case 0xD0u:
    case 0xD2u: case 0xD3u: case 0xD4u: case 0xD5u:
    case 0xDBu: case 0xDEu: case 0xDFu:
    case 0xE0u: case 0xE1u: case 0xE7u: case 0xE8u: case 0xE9u:
        return true;
    default:
        return false;
    }
}

bool ge_command_affects_lighting(std::uint32_t command) noexcept {   // 1190-1197
    return command == 0x17u ||
        (command >= 0x18u && command <= 0x1Bu) ||
        command == 0x53u ||
        (command >= 0x54u && command <= 0x58u) ||
        (command >= 0x5Bu && command <= 0x5Du) ||
        (command >= 0x5Fu && command <= 0x9Au);
}

std::uint32_t ge_relative_address(std::uint32_t data) {             // 3277-3281
    const std::uint32_t base_extended = ((ge_state.commands[kGeCommandBase] & 0x000F0000u) << 8u) |
                                        (data & 0x00FFFFFFu);
    return (ge_state.offset_address + base_extended) & 0x0FFFFFFFu;
}

std::uint32_t ge_list_status(const GeListRecord &list) {            // 3283-3300
    switch (list.state) {
    case GeListState::Completed:
    case GeListState::None: return 0u;
    case GeListState::Queued: return 1u;
    case GeListState::Running: return 2u;
    case GeListState::Stalled: return 3u;
    case GeListState::Paused: return 4u;
    case GeListState::Error: return 0x80000100u;
    }
    return 0x80000100u;
}

void set_success(psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); }

// --- Context buffer (1177-1254) --------------------------------------------
constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 16> kGeContextCommandRanges{{
    {0x00u, 0x02u}, {0x10u, 0x10u}, {0x12u, 0x28u}, {0x2Cu, 0x33u},
    {0x36u, 0x38u}, {0x42u, 0x4Du}, {0x50u, 0x51u}, {0x53u, 0x58u},
    {0x5Bu, 0xB5u}, {0xB8u, 0xC3u}, {0xC5u, 0xD0u}, {0xD2u, 0xE9u},
    {0xEBu, 0xECu}, {0xEEu, 0xEEu}, {0xF0u, 0xF6u}, {0xF8u, 0xF9u},
}};

std::uint32_t ge_float24_command(std::uint32_t command, float value) {
    return (command << 24u) | ((std::bit_cast<std::uint32_t>(value) >> 8u) & 0x00FFFFFFu);
}

void write_ge_context_buffer(psprecomp::Runtime &runtime, std::uint32_t address, const GeState &state) {
    runtime.memory().zero(address, 512u * 4u);
    runtime.memory().store32(address + 5u * 4u, state.vertex_address);
    runtime.memory().store32(address + 6u * 4u, state.index_address);
    runtime.memory().store32(address + 7u * 4u, state.offset_address);
    std::uint32_t word = 17u;
    for (const auto [first, last] : kGeContextCommandRanges)
        for (std::uint32_t command = first; command <= last; ++command)
            runtime.memory().store32(address + word++ * 4u, state.commands[command]);
    const auto save_matrix = [&](std::uint32_t number_command, std::uint32_t data_command, const auto &matrix) {
        runtime.memory().store32(address + word++ * 4u, number_command << 24u);
        for (float value : matrix)
            runtime.memory().store32(address + word++ * 4u, ge_float24_command(data_command, value));
    };
    save_matrix(0x2Au, 0x2Bu, state.transform.bones);
    save_matrix(0x3Au, 0x3Bu, state.transform.world);
    save_matrix(0x3Cu, 0x3Du, state.transform.view);
    save_matrix(0x3Eu, 0x3Fu, state.transform.projection);
    save_matrix(0x40u, 0x41u, state.transform.texture);
    runtime.memory().store32(address + word++ * 4u, (0x2Au << 24u) | (state.transform.bone_cursor & 0x7Fu));
    runtime.memory().store32(address + word++ * 4u, (0x3Au << 24u) | (state.transform.world_cursor & 0xFu));
    runtime.memory().store32(address + word++ * 4u, (0x3Cu << 24u) | (state.transform.view_cursor & 0xFu));
    runtime.memory().store32(address + word++ * 4u, (0x3Eu << 24u) | (state.transform.projection_cursor & 0xFu));
    runtime.memory().store32(address + word++ * 4u, (0x40u << 24u) | (state.transform.texture_cursor & 0xFu));
    runtime.memory().store32(address + word++ * 4u, 0x0C000000u);
}

void save_ge_list_context(psprecomp::Runtime &runtime, GeListRecord &record) {
    if (record.context_address == 0u) return;
    record.has_saved_context = true;
    record.saved_commands = ge_state.commands;
    record.saved_transform = ge_state.transform;
    record.saved_offset_address = ge_state.offset_address;
    record.saved_vertex_address = ge_state.vertex_address;
    record.saved_index_address = ge_state.index_address;
    record.saved_bounding_box_result = ge_state.bounding_box_result;
    write_ge_context_buffer(runtime, record.context_address, ge_state);
}

void restore_ge_list_context(const GeListRecord &record) {
    if (!record.has_saved_context) return;
    ge_state.commands = record.saved_commands;
    ++ge_draw_state_revision;
    ++ge_lighting_state_revision;
    ++ge_camera_state_revision;
    ge_state.transform = record.saved_transform;
    ge_state.offset_address = record.saved_offset_address;
    ge_state.vertex_address = record.saved_vertex_address;
    ge_state.index_address = record.saved_index_address;
    ge_state.bounding_box_result = record.saved_bounding_box_result;
}

// --- Callbacks (3900-3915) --------------------------------------------------
bool append_ge_callback(const GeListRecord &list, bool signal, std::uint16_t token,
                        std::uint32_t next_pc, std::vector<GuestCallbackInvocation> &callbacks) {
    const auto found = ge_callback_table.callbacks.find(list.callback_id);
    if (found == ge_callback_table.callbacks.end()) return false;
    const GeCallbackRecord &registered = found->second;
    const std::uint32_t function = signal ? registered.signal_function : registered.finish_function;
    const std::uint32_t argument = signal ? registered.signal_argument : registered.finish_argument;
    if (function == 0u) return false;
    const std::uint32_t sdk = g_options.compiled_sdk_version ? g_options.compiled_sdk_version() : 0u;
    callbacks.push_back(GuestCallbackInvocation{function, token, argument, sdk <= 0x02000010u ? 0u : next_pc});
    return true;
}

// Ends a GE HLE: resume the caller past the import (v0 = result), after the
// list's callbacks if there are any. The callbacks run as guest code on this
// thread through the shared 0x4 trampoline (guest_calls.hpp).
void finish_hle(psprecomp::AllegrexContext &ctx, std::uint32_t result,
                std::vector<GuestCallbackInvocation> callbacks) {
    psprecomp::AllegrexContext resume = ctx;
    resume.set_gpr(2, result);
    resume.pc = ctx.gpr[31];
    g_stats.callbacks_run += callbacks.size();
    if (ge_diag_enabled())
        for (const auto &call : callbacks)
            std::cerr << "[ge] callback function=" << psprecomp::hex32(call.function)
                      << " a0=" << psprecomp::hex32(call.a0) << " a1=" << psprecomp::hex32(call.a1) << "\n";
    run_guest_calls(ctx, resume, std::move(callbacks));
}

// PSPRECOMP_GE_FRAME_DUMP=1 (with PSPRECOMP_FRAME_DUMP_DIR): after each completed
// list, dump the GE's render target (FBP 0x9C, FBW 0x9D, PSM 0xD2) with the same
// capture code as the display dumps (changed frames only). Shows what the GE draws
// before the game ever calls sceDisplaySetFrameBuf.
void dump_ge_target(psprecomp::Runtime &runtime) {
    static const bool enabled = std::getenv("PSPRECOMP_GE_FRAME_DUMP") != nullptr;
    if (!enabled) return;
    const std::uint32_t stride = ge_state.commands[0x9Du] & 0x7FCu;
    if (stride == 0u) return;
    vcs::capture_frame_if_requested(runtime.memory(), vcs::FramebufferDescription{
        0x04000000u | (ge_state.commands[0x9Cu] & 0x001FFFF0u), 480u, 272u, stride,
        ge_state.commands[0xD2u] & 3u});
}

// --- Display-list execution (4246-4690, synchronous) ------------------------
bool execute_ge_list(psprecomp::Runtime &runtime, GeListRecord &list,
                     std::vector<GuestCallbackInvocation> &callbacks) {
    perf::Scope perf_scope(perf::Ge);
    constexpr std::uint64_t kMaximumCommandsPerRun = 4'000'000u;
    list.state = GeListState::Running;
    std::uint64_t commands_this_run = 0u;
    while (commands_this_run < kMaximumCommandsPerRun) {
        if (list.stall != 0u && list.pc == list.stall) {
            list.state = GeListState::Stalled;
            return true;
        }
        if ((list.pc & 3u) != 0u || !runtime.memory().contains(list.pc, 4u)) {
            list.state = GeListState::Error;
            runtime.stop("GE display list PC is invalid: " + psprecomp::hex32(list.pc));
            return false;
        }
        const std::uint32_t op = runtime.memory().load32(list.pc);
        const std::uint32_t op_pc = list.pc;
        const std::uint32_t command = op >> 24u;
        const std::uint32_t data = op & 0x00FFFFFFu;
        const std::uint32_t previous_command = ge_state.commands[command];
        ge_state.commands[command] = op;
        if (op != previous_command && ge_command_affects_gpu_draw_descriptor(command))
            ++ge_draw_state_revision;
        if (op != previous_command && ge_command_affects_lighting(command))
            ++ge_lighting_state_revision;
        if (command >= 0x3Cu && command <= 0x3Fu)
            ++ge_camera_state_revision;
        else if (((command >= 0x42u && command <= 0x47u) || command == 0x4Cu || command == 0x4Du) &&
                 op != previous_command)
            ++ge_camera_state_revision;
        if (command >= 0x2Au && command <= 0x41u)  // 0x40/0x41: texture-generation matrix (BBS shadow projection), was dropped. 2026-11-18
            vcs::update_ge_transform_state(ge_state.transform, command, data);
        ++list.executed_commands;
        ++commands_this_run;
        ++g_stats.commands;
        std::uint32_t next_pc = (op_pc + 4u) & 0x0FFFFFFFu;

        switch (command) {
        case kGeCommandNop:
            break;
        case kGeCommandVertexAddress:
            ge_state.vertex_address = ge_relative_address(data);
            break;
        case kGeCommandIndexAddress:
            ge_state.index_address = ge_relative_address(data);
            break;
        case kGeCommandPrimitive: {
            // (VCS also folds consecutive triangle-list PRIMs into one draw, a
            // speed optimization; left out here for simplicity.)
            ++g_stats.primitives;
            // PSPRECOMP_GE_NO_RENDER=1: lists and callbacks run, nothing is drawn
            // (isolates a rasterizer problem from the rest of boot).
            static const bool no_render = std::getenv("PSPRECOMP_GE_NO_RENDER") != nullptr;
            if (no_render) break;
            GeRenderStats render_stats{};
            std::string render_error;
            if (!vcs::render_ge_primitive(runtime.memory(), ge_state.commands, ge_state.transform,
                                          ge_state.vertex_address, ge_state.index_address, data,
                                          render_stats, render_error, 1u, ge_draw_state_revision,
                                          ge_camera_state_revision, ge_lighting_state_revision, false)) {
                list.state = GeListState::Error;
                runtime.stop("GE rasterizer failed at " + psprecomp::hex32(op_pc) + ": " + render_error);
                return false;
            }
            ge_state.vertex_address = render_stats.next_vertex_address;
            ge_state.index_address = render_stats.next_index_address;
            break;
        }
        case kGeCommandBoundingBox: {
            GeBoundingBoxResult result{};
            std::string bbox_error;
            if (!vcs::test_ge_bounding_box(runtime.memory(), ge_state.commands, ge_state.transform,
                                           ge_state.vertex_address, ge_state.index_address,
                                           data & 0xFFFFu, result, bbox_error)) {
                list.state = GeListState::Error;
                runtime.stop("GE BBOX failed at " + psprecomp::hex32(op_pc) + ": " + bbox_error);
                return false;
            }
            ge_state.bounding_box_result = result.visible;
            ge_state.vertex_address = result.next_vertex_address;
            ge_state.index_address = result.next_index_address;
            break;
        }
        case kGeCommandJump:
            next_pc = ge_relative_address(data & 0x00FFFFFCu);
            break;
        case kGeCommandBoundingBoxJump:
            if (!ge_state.bounding_box_result) next_pc = ge_relative_address(data & 0x00FFFFFCu);
            break;
        case kGeCommandCall:
            if (list.stack.size() >= list.stack_capacity) {
                list.state = GeListState::Error;
                runtime.stop("GE display-list CALL stack overflow at " + psprecomp::hex32(op_pc));
                return false;
            }
            list.stack.push_back(GeStackEntry{next_pc, ge_state.offset_address, ge_state.commands[kGeCommandBase]});
            next_pc = ge_relative_address(data & 0x00FFFFFCu);
            break;
        case kGeCommandReturn:
            if (list.stack.empty()) {
                list.state = GeListState::Error;
                runtime.stop("GE display-list RET with empty stack at " + psprecomp::hex32(op_pc));
                return false;
            } else {
                const GeStackEntry entry = list.stack.back();
                list.stack.pop_back();
                ge_state.offset_address = entry.offset_address;
                next_pc = entry.pc & 0x0FFFFFFFu;
            }
            break;
        case kGeCommandOffsetAddress:
            ge_state.offset_address = op << 8u;
            break;
        case kGeCommandOrigin:
            ge_state.offset_address = op_pc;
            break;
        case kGeCommandEnd: {
            if (op_pc < 4u || !runtime.memory().contains(op_pc - 4u, 4u)) break;
            const std::uint32_t previous = runtime.memory().load32(op_pc - 4u);
            const std::uint32_t previous_command_id = previous >> 24u;
            if (previous_command_id == kGeCommandSignal) {
                const std::uint8_t behavior = static_cast<std::uint8_t>((previous >> 16u) & 0xFFu);
                const std::uint16_t token = static_cast<std::uint16_t>(previous & 0xFFFFu);
                const std::uint32_t end_data = op & 0xFFFFu;
                list.signal_behavior = behavior;
                list.callback_token = token;
                switch (behavior) {
                case kGeSignalHandlerSuspend:
                case kGeSignalHandlerContinue:
                    (void)append_ge_callback(list, true, token, next_pc, callbacks);
                    break;
                case kGeSignalHandlerPause:
                    break; // The callback is delivered by the next FINISH/END pair.
                case kGeSignalSync:
                    break;
                case kGeSignalJump:
                case kGeSignalRelativeJump:
                case kGeSignalOriginJump: {
                    const std::uint32_t combined = ((static_cast<std::uint32_t>(token) << 16u) | end_data) & 0x0FFFFFFCu;
                    if (behavior == kGeSignalRelativeJump) next_pc = (combined + op_pc - 4u) & 0x0FFFFFFFu;
                    else if (behavior == kGeSignalOriginJump) next_pc = ge_relative_address(combined);
                    else next_pc = combined;
                    break;
                }
                case kGeSignalCall:
                case kGeSignalRelativeCall:
                case kGeSignalOriginCall: {
                    if (list.stack.size() >= list.stack_capacity) {
                        list.state = GeListState::Error;
                        runtime.stop("GE SIGNAL CALL stack overflow at " + psprecomp::hex32(op_pc));
                        return false;
                    }
                    const std::uint32_t combined = ((static_cast<std::uint32_t>(token) << 16u) | end_data) & 0x0FFFFFFCu;
                    std::uint32_t target = combined;
                    if (behavior == kGeSignalRelativeCall) target = (combined + op_pc - 4u) & 0x0FFFFFFFu;
                    else if (behavior == kGeSignalOriginCall) target = ge_relative_address(combined);
                    list.stack.push_back(GeStackEntry{next_pc, ge_state.offset_address, ge_state.commands[kGeCommandBase]});
                    next_pc = target;
                    break;
                }
                case kGeSignalReturn:
                    if (list.stack.empty()) {
                        list.state = GeListState::Error;
                        runtime.stop("GE SIGNAL RET with empty stack at " + psprecomp::hex32(op_pc));
                        return false;
                    } else {
                        const GeStackEntry entry = list.stack.back();
                        list.stack.pop_back();
                        ge_state.offset_address = entry.offset_address;
                        if (ge_state.commands[kGeCommandBase] != entry.base_command) {
                            ge_state.commands[kGeCommandBase] = entry.base_command;
                            ++ge_draw_state_revision;
                        }
                        next_pc = entry.pc & 0x0FFFFFFFu;
                    }
                    break;
                default:
                    list.state = GeListState::Error;
                    runtime.stop("Unsupported GE SIGNAL behavior " + std::to_string(behavior) +
                                 " at " + psprecomp::hex32(op_pc));
                    return false;
                }
            } else if (previous_command_id == kGeCommandFinish) {
                const std::uint16_t token = static_cast<std::uint16_t>(previous & 0xFFFFu);
                list.callback_token = token;
                if (list.signal_behavior == kGeSignalHandlerPause) {
                    list.state = GeListState::Paused;
                    (void)append_ge_callback(list, true, token, next_pc, callbacks);
                } else {
                    list.state = GeListState::Completed;
                    ++g_stats.lists_completed;
                    dump_ge_target(runtime);
                    restore_ge_list_context(list);
                    (void)append_ge_callback(list, false, token, next_pc, callbacks);
                }
                list.pc = next_pc;
                return true;
            }
            break;
        }
        default:
            // State commands stay in ge_state.commands; the renderer reads them.
            break;
        }
        list.pc = next_pc;
    }
    list.state = GeListState::Error;
    runtime.stop("GE display list exceeded the command safety limit at " + psprecomp::hex32(list.pc));
    return false;
}

std::uint32_t allocate_ge_list_id() {                                // 4837-4849
    for (std::uint32_t attempt = 0; attempt < 64u; ++attempt) {
        const std::uint32_t raw = (ge_list_table.next_raw_id + attempt) % 64u;
        const std::uint32_t guest = kGeListIdMagic ^ raw;
        const auto found = ge_list_table.lists.find(guest);
        if (found == ge_list_table.lists.end() || found->second.state == GeListState::Completed ||
            found->second.state == GeListState::None) {
            ge_list_table.next_raw_id = (raw + 1u) % 64u;
            return guest;
        }
    }
    return 0u;
}

// sceGeListEnQueue(Head)(list, stall, cbid, option) (4852-4905, 4965-5005).
void enqueue_ge_display_list(psprecomp::Runtime &runtime, psprecomp::AllegrexContext &ctx, bool head) {
    const std::uint32_t list_address = ctx.gpr[4] & 0x0FFFFFFFu;
    const std::uint32_t stall_address = ctx.gpr[5] & 0x0FFFFFFFu;
    const std::int32_t callback_id = static_cast<std::int32_t>(ctx.gpr[6]);
    const std::uint32_t option_address = ctx.gpr[7];
    if ((list_address & 3u) != 0u || (stall_address & 3u) != 0u ||
        !runtime.memory().contains(list_address, 4u)) {
        ctx.set_gpr(2, 0x80000103u);
        return;
    }
    GeListRecord record{};
    record.start_pc = list_address;
    record.pc = list_address;
    record.stall = stall_address;
    record.callback_id = callback_id;
    record.state = GeListState::Queued;
    record.stack_capacity = 32u;
    if (option_address != 0u) {
        if (!runtime.memory().contains(option_address, 4u)) { ctx.set_gpr(2, 0x800200D3u); return; }
        const std::uint32_t size = runtime.memory().load32(option_address);
        if (size >= 8u) {
            if (!runtime.memory().contains(option_address, 8u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            record.context_address = runtime.memory().load32(option_address + 4u);
        }
        if (size >= 16u) {
            if (!runtime.memory().contains(option_address, 16u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            const std::uint32_t stack_count = runtime.memory().load32(option_address + 8u);
            record.stack_address = runtime.memory().load32(option_address + 12u);
            if (stack_count >= 256u) { ctx.set_gpr(2, 0x80000104u); return; }
            if (stack_count != 0u) record.stack_capacity = stack_count;
        }
    }
    if (record.context_address != 0u && !runtime.memory().contains(record.context_address, 512u * 4u)) {
        ctx.set_gpr(2, 0x800200D3u);
        return;
    }
    for (const auto &[id, active] : ge_list_table.lists) {
        (void)id;
        if (active.start_pc == list_address && active.state != GeListState::Completed &&
            active.state != GeListState::None && active.state != GeListState::Error) {
            ctx.set_gpr(2, 0x80000021u);
            return;
        }
    }
    const std::uint32_t guest_id = allocate_ge_list_id();
    if (guest_id == 0u) { ctx.set_gpr(2, 0x80020190u); return; }
    record.guest_id = guest_id;
    if (record.context_address != 0u) save_ge_list_context(runtime, record);
    auto [found, inserted] = ge_list_table.lists.insert_or_assign(guest_id, std::move(record));
    (void)inserted;
    if (head) ge_list_table.queue.insert(ge_list_table.queue.begin(), guest_id);
    else ge_list_table.queue.push_back(guest_id);
    GeListRecord &list = found->second;
    ++g_stats.lists_enqueued;
    if (ge_diag_enabled())
        std::cerr << "[ge] enqueue id=" << psprecomp::hex32(guest_id) << " list=" << psprecomp::hex32(list.start_pc)
                  << " stall=" << psprecomp::hex32(list.stall) << " cbid=" << callback_id << "\n";
    std::vector<GuestCallbackInvocation> callbacks;
    if (!execute_ge_list(runtime, list, callbacks)) return;
    if (ge_diag_enabled())
        std::cerr << "[ge] list id=" << psprecomp::hex32(guest_id) << " state=" << static_cast<int>(list.state)
                  << " commands=" << list.executed_commands << " callbacks=" << callbacks.size() << "\n";
    finish_hle(ctx, guest_id, std::move(callbacks));
}

void reset_ge_state() {                                              // 5303-5311
    ge_edram_translation = 0u;
    ge_callback_table = GeCallbackTable{};
    ge_state = GeState{};
    ++ge_draw_state_revision;
    ++ge_lighting_state_revision;
    ++ge_camera_state_revision;
    vcs::reset_ge_transform_state(ge_state.transform);
    ge_list_table = GeListTable{};
    g_stats = GeDisplayStats{};
}

} // namespace

const GeDisplayStats &ge_display_stats() noexcept { return g_stats; }

void ge_display_present_gpu_frame(psprecomp::Runtime &runtime, std::uint32_t frame_buffer,
                                  std::uint32_t stride, std::uint32_t pixel_format, std::uint64_t vblank) {
    perf::Scope perf_scope(perf::Present);
    if (!vcs::ge_gpu_backend_active()) return;
    vcs::ge_gpu_backend_set_display_framebuffer(frame_buffer);
    if (!vcs::ge_gpu_backend_finish_color_frame(vblank)) return;
    if (vcs::ge_gpu_backend_presents_directly()) return;   // the swapchain shows it
    const std::span<const std::byte> rgba = vcs::ge_gpu_backend_game_frame_rgba();
    const vcs::GeGpuBackendReport report = vcs::ge_gpu_backend_report();
    const std::uint32_t source_width = report.offscreen_width;
    const std::uint32_t source_height = report.offscreen_height;
    if (rgba.empty() || source_width == 0u || source_height == 0u || stride < 480u || pixel_format > 3u ||
        rgba.size() < static_cast<std::size_t>(source_width) * source_height * 4u)
        return;
    constexpr std::uint32_t kWidth = 480u, kHeight = 272u;
    const std::uint32_t bytes_per_pixel = pixel_format == 3u ? 4u : 2u;
    const std::uint32_t base = frame_buffer & 0x0FFFFFFFu;
    if (!runtime.memory().contains(base, (stride * (kHeight - 1u) + kWidth) * bytes_per_pixel)) return;
    for (std::uint32_t y = 0u; y < kHeight; ++y) {
        // Point sampling at pixel centres: exact when the target is 480x272.
        const std::uint32_t sy = std::min(source_height - 1u, (2u * y + 1u) * source_height / (2u * kHeight));
        for (std::uint32_t x = 0u; x < kWidth; ++x) {
            const std::uint32_t sx = std::min(source_width - 1u, (2u * x + 1u) * source_width / (2u * kWidth));
            const std::byte *p = rgba.data() + (static_cast<std::size_t>(sy) * source_width + sx) * 4u;
            const std::uint32_t r = std::to_integer<std::uint32_t>(p[0]), g = std::to_integer<std::uint32_t>(p[1]);
            const std::uint32_t b = std::to_integer<std::uint32_t>(p[2]), a = std::to_integer<std::uint32_t>(p[3]);
            const std::uint32_t address = base + (y * stride + x) * bytes_per_pixel;
            switch (pixel_format) {
            case 0u: runtime.memory().store16(address, static_cast<std::uint16_t>((r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11))); break;
            case 1u: runtime.memory().store16(address, static_cast<std::uint16_t>((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15))); break;
            case 2u: runtime.memory().store16(address, static_cast<std::uint16_t>((r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12))); break;
            default: runtime.memory().store32(address, r | (g << 8) | (b << 16) | (a << 24)); break;
            }
        }
    }
    vcs::capture_frame_if_requested(runtime.memory(), vcs::FramebufferDescription{
        0x04000000u | (frame_buffer & 0x001FFFFFu), kWidth, kHeight, stride, pixel_format});
}

void install_ge_display(psprecomp::Runtime &runtime, GeDisplayOptions options) {
    g_options = std::move(options);
    reset_ge_state();
    install_guest_calls(runtime);

    // HLEs (6497-6737, synchronous branches).
    runtime.register_hle("sceGe_user", 0xE47E40E4u,   // sceGeEdramGetAddr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ctx.set_gpr(2, psprecomp::GuestMemory::kVramPhysicalBase);
        });
    runtime.register_hle("sceGe_user", 0x1F6752ADu,   // sceGeEdramGetSize
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ctx.set_gpr(2, psprecomp::GuestMemory::kVramSize);
        });
    runtime.register_hle("sceGe_user", 0xB77905EAu,   // sceGeEdramSetAddrTranslation
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t requested = ctx.gpr[4];
            const bool valid_range = requested == 0u || (requested >= 0x200u && requested <= 0x1000u);
            const bool power_of_two = requested == 0u || (requested & (requested - 1u)) == 0u;
            if (!valid_range || !power_of_two) { ctx.set_gpr(2, 0x800001FEu); return; }
            const std::uint32_t previous = ge_edram_translation;
            ge_edram_translation = requested;
            ctx.set_gpr(2, previous);
        });
    runtime.register_hle("sceGe_user", 0xA4FC06A4u,   // sceGeSetCallback
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t callback_data = ctx.gpr[4];
            if (callback_data == 0u || !rt.memory().contains(callback_data, 16u)) {
                ctx.set_gpr(2, 0x800200D3u);
                return;
            }
            GeCallbackRecord record{rt.memory().load32(callback_data + 0u), rt.memory().load32(callback_data + 4u),
                                    rt.memory().load32(callback_data + 8u), rt.memory().load32(callback_data + 12u)};
            const std::int32_t uid = ge_callback_table.next_uid++;
            ge_callback_table.callbacks.emplace(uid, record);
            if (ge_diag_enabled())
                std::cerr << "[ge] set-callback uid=" << uid << " signal=" << psprecomp::hex32(record.signal_function)
                          << " finish=" << psprecomp::hex32(record.finish_function) << "\n";
            ctx.set_gpr(2, static_cast<std::uint32_t>(uid));
        });
    runtime.register_hle("sceGe_user", 0x05DB22CEu,   // sceGeUnsetCallback
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::int32_t uid = static_cast<std::int32_t>(ctx.gpr[4]);
            ctx.set_gpr(2, ge_callback_table.callbacks.erase(uid) == 1u ? 0u : 0x80000100u);
        });
    runtime.register_hle("sceGe_user", 0xAB49E76Au,   // sceGeListEnQueue
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) { enqueue_ge_display_list(rt, ctx, false); });
    runtime.register_hle("sceGe_user", 0x1C0D95A6u,   // sceGeListEnQueueHead
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) { enqueue_ge_display_list(rt, ctx, true); });
    runtime.register_hle("sceGe_user", 0x5FB86AB0u,   // sceGeListDeQueue
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t id = ctx.gpr[4];
            const auto found = ge_list_table.lists.find(id);
            if (found == ge_list_table.lists.end()) { ctx.set_gpr(2, 0x80000100u); return; }
            if (found->second.state == GeListState::Running) { ctx.set_gpr(2, 0x800201A7u); return; }
            found->second.state = GeListState::None;
            ge_list_table.queue.erase(std::remove(ge_list_table.queue.begin(), ge_list_table.queue.end(), id),
                                      ge_list_table.queue.end());
            set_success(ctx);
        });
    runtime.register_hle("sceGe_user", 0xE0D68148u,   // sceGeListUpdateStallAddr
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t id = ctx.gpr[4];
            if ((ctx.gpr[5] & 3u) != 0u) { ctx.set_gpr(2, 0x80000103u); return; }
            const auto found = ge_list_table.lists.find(id);
            if (found == ge_list_table.lists.end()) { ctx.set_gpr(2, 0x80000100u); return; }
            found->second.stall = ctx.gpr[5] & 0x0FFFFFFFu;
            std::vector<GuestCallbackInvocation> callbacks;
            if (found->second.state == GeListState::Stalled && !execute_ge_list(rt, found->second, callbacks)) return;
            finish_hle(ctx, 0u, std::move(callbacks));
        });
    runtime.register_hle("sceGe_user", 0x03444EB4u,   // sceGeListSync(id, mode)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t id = ctx.gpr[4];
            if (ctx.gpr[5] > 1u) { ctx.set_gpr(2, 0x800001FEu); return; }
            const auto found = ge_list_table.lists.find(id);
            if (found == ge_list_table.lists.end()) { ctx.set_gpr(2, 0x80000100u); return; }
            ctx.set_gpr(2, ctx.gpr[5] == 1u ? ge_list_status(found->second)
                         : (found->second.state == GeListState::Completed ? 0u : ge_list_status(found->second)));
        });
    runtime.register_hle("sceGe_user", 0xB287BD61u,   // sceGeDrawSync(mode)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] > 1u) { ctx.set_gpr(2, 0x800001FEu); return; }
            std::uint32_t state = 0u;
            for (const auto &[id, list] : ge_list_table.lists) {
                (void)id;
                state = std::max(state, ge_list_status(list));
            }
            ctx.set_gpr(2, ctx.gpr[4] == 0u ? 0u : state);
        });
    runtime.register_hle("sceGe_user", 0xB448EC0Du,   // sceGeBreak: lists already ran; nothing to stop
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { set_success(ctx); });
    runtime.register_hle("sceGe_user", 0x4C06E472u,   // sceGeContinue: resume paused lists
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            std::vector<GuestCallbackInvocation> callbacks;
            for (auto &[id, list] : ge_list_table.lists) {
                (void)id;
                if (list.state != GeListState::Paused) continue;
                list.signal_behavior = 0u;
                if (!execute_ge_list(rt, list, callbacks)) return;
            }
            finish_hle(ctx, 0u, std::move(callbacks));
        });
    runtime.register_hle("sceGe_user", 0xDC93CFEFu,   // sceGeGetCmd
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t command = ctx.gpr[4];
            ctx.set_gpr(2, command < ge_state.commands.size() ? ge_state.commands[command] : 0x80000102u);
        });
    runtime.register_hle("sceGe_user", 0x438A385Au,   // sceGeSaveContext
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] == 0u || !rt.memory().contains(ctx.gpr[4], 512u * 4u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            for (std::uint32_t index = 0u; index < ge_state.commands.size(); ++index)
                rt.memory().store32(ctx.gpr[4] + index * 4u, ge_state.commands[index]);
            for (std::uint32_t index = static_cast<std::uint32_t>(ge_state.commands.size()); index < 512u; ++index)
                rt.memory().store32(ctx.gpr[4] + index * 4u, 0u);
            set_success(ctx);
        });
    runtime.register_hle("sceGe_user", 0x0BF608FBu,   // sceGeRestoreContext
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] == 0u || !rt.memory().contains(ctx.gpr[4], 512u * 4u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            for (std::uint32_t index = 0u; index < ge_state.commands.size(); ++index)
                ge_state.commands[index] = rt.memory().load32(ctx.gpr[4] + index * 4u);
            ++ge_draw_state_revision;
            ++ge_lighting_state_revision;
            ++ge_camera_state_revision;
            ge_state.offset_address = ge_state.commands[kGeCommandOffsetAddress] << 8u;
            set_success(ctx);
        });
}

// Save states (2026-11-18): GE registers/transform, queued display lists, callbacks. The renderer's cached
// decode state is invalidated on load (revisions bumped).
void serialize_ge_display_state(StateIO &io) {
    io.section("ge_display");
    io(ge_edram_translation);
    io(ge_callback_table.next_uid);
    io(ge_callback_table.callbacks);
    io(ge_state);
    io(ge_list_table.next_raw_id);
    io(ge_list_table.queue);
    std::uint64_t n = ge_list_table.lists.size();
    io(n);
    auto record = [&io](GeListRecord &r) {
        io(r.guest_id); io(r.start_pc); io(r.pc); io(r.stall); io(r.callback_id); io(r.context_address);
        io(r.stack_address); io(r.stack_capacity); io(r.state); io(r.signal_behavior); io(r.callback_token);
        io(r.stack); io(r.executed_commands); io(r.has_saved_context); io(r.saved_commands);
        io(r.saved_transform); io(r.saved_offset_address); io(r.saved_vertex_address); io(r.saved_index_address);
        io(r.saved_bounding_box_result);
    };
    if (io.loading()) {
        ge_list_table.lists.clear();
        for (std::uint64_t i = 0; i < n; ++i) {
            std::uint32_t id{};
            io(id);
            record(ge_list_table.lists[id]);
        }
        ++ge_draw_state_revision;
        ++ge_lighting_state_revision;
        ++ge_camera_state_revision;
    } else {
        for (auto &[id, r] : ge_list_table.lists) {
            std::uint32_t key = id;
            io(key);
            record(r);
        }
    }
}

} // namespace psphost
