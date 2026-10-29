// Host-side test of a game's ThreadManager (no game code, no ISO).
//
// Fake guest threads are tiny state machines registered as "recompiled
// functions"; they call the real HLEs through import wrappers that work like
// the generated ones (generated_registry.cpp: return to ra unless the HLE
// switched threads). Each scenario reproduces a scheduling pattern seen in a
// real run and checks that every thread still makes progress.
//
// Build and run at home: .\psp.ps1 test -Game pw|bbs (the SchedulerTest target
// in each game's CMakeLists.txt: this file + host/thread_manager.cpp + the VCS
// renderer set + host-shared/ge_display.cpp, linked with d3d12/dxgi/d3dcompiler).
// By hand with the drive's llvm-mingw clang: the same sources, -std=c++20
// -static -DGAME_NS=peace_walker (or bbs), include dirs psp-native-runtime/include,
// profiles/vcs/host, host-shared and the game's host/, plus src/*.cpp.
// Exit code 0 = all scenarios passed. Run it after any thread_manager or GE change.
//
// Checked 2026-10-28 (work PC, clang): the 10/28 S2b scheduler fails scenario
// 1 exactly like the game (Main 0 frames, draw/Stream 333k loops, dispatch
// limit) and scenario 3; the S2c scheduler passes all six, PW and BBS.

#include "display_state.hpp"
#include "ge_display.hpp"
#include "interrupts.hpp"
#include "thread_manager.hpp"

#include "psprecomp/runtime.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>

#ifndef GAME_NS
#error "build with -DGAME_NS=peace_walker or -DGAME_NS=bbs"
#endif

using psprecomp::AllegrexContext;
using psprecomp::Runtime;

namespace {

constexpr std::uint32_t kStubBase = 0x08A00000u;  // import wrappers
constexpr std::uint32_t kCodeBase = 0x08B00000u;  // fake guest code
constexpr std::uint32_t kDataBase = 0x08C00000u;  // strings

struct Import { const char *library; std::uint32_t nid; };
std::map<std::uint32_t, Import> g_imports;
std::map<std::uint32_t, std::function<void(AllegrexContext &)>> g_code;
Runtime *g_rt{};

// Same shape as generated_registry.cpp's import_N wrappers.
void import_wrapper(Runtime &rt, AllegrexContext &ctx) {
    const auto token = psprecomp::capture_runtime_execution_context();
    const std::uint32_t import_pc = ctx.pc;
    const std::uint32_t return_address = ctx.gpr[31];
    const Import &imp = g_imports.at(import_pc);
    rt.invoke_import(imp.library, imp.nid, ctx);
    if (!rt.stopped() && psprecomp::runtime_execution_context_matches(token) && ctx.pc == import_pc)
        ctx.pc = return_address;
}

void code_trampoline(Runtime &, AllegrexContext &ctx) { g_code.at(ctx.pc)(ctx); }

std::uint32_t g_next_stub = kStubBase;
std::uint32_t stub(const char *library, std::uint32_t nid) {
    for (const auto &[pc, imp] : g_imports)
        if (imp.nid == nid && std::strcmp(imp.library, library) == 0) return pc;
    const std::uint32_t pc = g_next_stub;
    g_next_stub += 8u;
    g_imports[pc] = Import{library, nid};
    g_rt->register_function(pc, &import_wrapper, std::string(library) + "_stub");
    return pc;
}

std::uint32_t g_next_code = kCodeBase;
// One guest "basic block": runs fn, which ends by calling an import or jumping.
std::uint32_t block(std::function<void(AllegrexContext &)> fn) {
    const std::uint32_t pc = g_next_code;
    g_next_code += 4u;
    g_code[pc] = std::move(fn);
    g_rt->register_function(pc, &code_trampoline, "test_block");
    return pc;
}

void call(AllegrexContext &ctx, std::uint32_t stub_pc, std::uint32_t return_pc,
          std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
    ctx.set_gpr(4u, a0); ctx.set_gpr(5u, a1); ctx.set_gpr(6u, a2); ctx.set_gpr(7u, a3);
    ctx.set_gpr(31u, return_pc);
    ctx.pc = stub_pc;
}

std::uint32_t g_next_string = kDataBase;
std::uint32_t guest_string(const char *text) {
    const std::uint32_t at = g_next_string;
    const std::size_t n = std::strlen(text) + 1u;
    for (std::size_t i = 0; i < n; ++i) g_rt->memory().store8(at + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(text[i]));
    g_next_string += static_cast<std::uint32_t>((n + 15u) & ~15u);
    return at;
}

constexpr std::uint32_t kCreateThread = 0x446D8DE6u, kStartThread = 0xF475845Du,
    kSleep = 0x9ACE131Eu, kWakeup = 0xD59EAD2Fu, kDelay = 0xCEADEB47u,
    kCreateSema = 0xD6DA4BA1u, kSignalSema = 0x3F53E640u, kWaitSemaCB = 0x6D212BACu,
    kVblank = 0x984C27E7u;

struct Result { std::string stop; bool ok; };

// Runs one scenario on a fresh runtime. build() wires the guest code and
// returns module_start's entry; check() inspects the counters afterwards.
bool run_scenario(const char *name, const std::function<std::uint32_t()> &build,
                  const std::function<bool(const std::string &)> &check) {
    Runtime rt;
    g_rt = &rt;
    g_imports.clear(); g_code.clear();
    g_next_stub = kStubBase; g_next_code = kCodeBase; g_next_string = kDataBase;
    GAME_NS::ThreadManager tm;
    tm.initialize(rt, 0x09FFFF00u);
    tm.install_hles(rt);
    psphost::install_ge_display(rt, psphost::GeDisplayOptions{[] { return 0x06060010u; }});
    psphost::install_interrupts(rt);
    rt.register_hle("Test", 1u, [](Runtime &r, AllegrexContext &) { r.stop("test done"); });
    const std::uint32_t entry = build();
    rt.run(entry, 2'000'000u);
    const std::string stop = rt.stopped() ? rt.stop_reason() : std::string("(no stop)");
    const bool ok = check(stop);
    std::printf("[%s] %s  stop: %s\n", ok ? "PASS" : "FAIL", name, stop.c_str());
    return ok;
}

// --- Scenario 1: the S2b pattern. module_start starts Main (48). Main starts
// draw (24), which sleeps until woken, and Stream (36), which delays forever.
// Main works, wakes draw every 10 frames and waits for vblank. Old scheduler:
// draw and Stream took turns and Main never ran again.
int s1_main_frames, s1_draw_wakes, s1_stream_loops;

std::uint32_t build_s1() {
    s1_main_frames = s1_draw_wakes = s1_stream_loops = 0;
    static std::int32_t draw_uid, stream_uid;
    // draw thread: loop { SleepThread; ++wakes }
    const std::uint32_t draw_loop = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kSleep), draw_loop + 4u); });
    block([=](AllegrexContext &c) { ++s1_draw_wakes; c.pc = draw_loop; });
    // Stream thread: loop { DelayThread(16666); ++loops }
    const std::uint32_t stream_loop = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kDelay), stream_loop + 4u, 16666u); });
    block([=](AllegrexContext &c) { ++s1_stream_loops; c.pc = stream_loop; });
    // Main: create+start draw, create+start Stream, then frames.
    const std::uint32_t main_entry = g_next_code;
    const std::uint32_t draw_name = guest_string("draw thread"), stream_name = guest_string("Stream Thread");
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), main_entry + 4u, draw_name, draw_loop, 24u, 0x1000u); });
    block([=](AllegrexContext &c) { draw_uid = static_cast<std::int32_t>(c.gpr[2]);
        call(c, stub("ThreadManForUser", kStartThread), main_entry + 8u, static_cast<std::uint32_t>(draw_uid)); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), main_entry + 12u, stream_name, stream_loop, 36u, 0x1000u); });
    block([=](AllegrexContext &c) { stream_uid = static_cast<std::int32_t>(c.gpr[2]);
        call(c, stub("ThreadManForUser", kStartThread), main_entry + 16u, static_cast<std::uint32_t>(stream_uid)); });
    const std::uint32_t frame = main_entry + 16u;
    block([=](AllegrexContext &c) {   // frame: ++frames; every 10th wakes draw; 300 frames = done
        ++s1_main_frames;
        if (s1_main_frames >= 300) { call(c, stub("Test", 1u), frame); return; }
        if (s1_main_frames % 10 == 0) call(c, stub("ThreadManForUser", kWakeup), frame + 4u, static_cast<std::uint32_t>(draw_uid));
        else c.pc = frame + 4u;
    });
    block([=](AllegrexContext &c) { call(c, stub("sceDisplay", kVblank), frame); });
    // module_start: create+start Main (48), then return (thread ends).
    const std::uint32_t start = g_next_code;
    const std::uint32_t main_name = guest_string("Main");
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), start + 4u, main_name, main_entry, 48u, 0x4000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 8u, c.gpr[2]); });
    block([=](AllegrexContext &c) { c.pc = 0u; c.set_gpr(31u, 0u); });   // return -> thread end
    return start;
}

// --- Scenario 2 (review finding 1): two threads hand work back and forth
// through semaphores and never leave the CPU idle; a higher-priority thread
// that delays must still get to run.
int s2_ping, s2_pong, s2_ticks;

std::uint32_t build_s2() {
    s2_ping = s2_pong = s2_ticks = 0;
    static std::uint32_t sema_a, sema_b;
    const std::uint32_t na = guest_string("a"), nb = guest_string("b");
    // ticker (20): loop { DelayThread; ++ticks }
    const std::uint32_t ticker = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kDelay), ticker + 4u, 1000u); });
    block([=](AllegrexContext &c) { ++s2_ticks; c.pc = ticker; });
    // pong (30): loop { WaitSemaCB(b); ++pong; SignalSema(a) }
    const std::uint32_t pong = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kWaitSemaCB), pong + 4u, sema_b, 1u); });
    block([=](AllegrexContext &c) { ++s2_pong; call(c, stub("ThreadManForUser", kSignalSema), pong, sema_a, 1u); });
    // ping (30, the module_start thread's child): loop { SignalSema(b); WaitSemaCB(a); ++ping }
    const std::uint32_t ping = g_next_code;
    block([=](AllegrexContext &c) {
        if (s2_ping >= 5000) { call(c, stub("Test", 1u), ping); return; }
        call(c, stub("ThreadManForUser", kSignalSema), ping + 4u, sema_b, 1u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kWaitSemaCB), ping + 8u, sema_a, 1u); });
    block([=](AllegrexContext &c) { ++s2_ping; c.pc = ping; });
    // module_start: semas, then start ticker (20), pong (30), ping (30), end.
    // (Ticker first: once ping and pong run, module_start (32) never does.)
    const std::uint32_t start = g_next_code;
    const std::uint32_t nt = guest_string("ticker"), npo = guest_string("pong"), npi = guest_string("ping");
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateSema), start + 4u, na, 0u, 0u, 1u); });
    block([=](AllegrexContext &c) { sema_a = c.gpr[2]; call(c, stub("ThreadManForUser", kCreateSema), start + 8u, nb, 0u, 0u, 1u); });
    block([=](AllegrexContext &c) { sema_b = c.gpr[2]; call(c, stub("ThreadManForUser", kCreateThread), start + 12u, nt, ticker, 20u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 16u, c.gpr[2]); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), start + 20u, npo, pong, 30u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 24u, c.gpr[2]); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), start + 28u, npi, ping, 30u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 32u, c.gpr[2]); });
    block([=](AllegrexContext &c) { c.pc = 0u; c.set_gpr(31u, 0u); });
    return start;
}

// --- Scenario 3: a thread sleeps and nobody ever wakes it, and nothing else
// runs: must stop with the "every thread waits" deadlock and the state dump,
// not spin until the dispatch budget.
std::uint32_t build_s3() {
    const std::uint32_t lonely = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kSleep), lonely); });
    const std::uint32_t start = g_next_code;
    const std::uint32_t n = guest_string("lonely");
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), start + 4u, n, lonely, 20u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 8u, c.gpr[2]); });
    block([=](AllegrexContext &c) { c.pc = 0u; c.set_gpr(31u, 0u); });
    return start;
}

// --- Scenario 4: plain sceKernelWaitSema on an empty semaphore must block until
// a SignalSema, then return 0 (it used to return 0x800201A8 at once).
constexpr std::uint32_t kWaitSema = 0x4E3A1105u;
int s4_waits_ok, s4_waits_bad, s4_signals;

std::uint32_t build_s4() {
    s4_waits_ok = s4_waits_bad = s4_signals = 0;
    static std::uint32_t sema;
    // waiter (20): loop { WaitSema(sema) -> check v0 }
    const std::uint32_t waiter = g_next_code;
    block([=](AllegrexContext &c) {
        if (s4_waits_ok + s4_waits_bad >= 50) { call(c, stub("Test", 1u), waiter); return; }
        call(c, stub("ThreadManForUser", kWaitSema), waiter + 4u, sema, 1u); });
    block([=](AllegrexContext &c) { (c.gpr[2] == 0u ? s4_waits_ok : s4_waits_bad) += 1; c.pc = waiter; });
    // signaller (40): loop { DelayThread; SignalSema(sema) }
    const std::uint32_t signaller = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kDelay), signaller + 4u, 1000u); });
    block([=](AllegrexContext &c) { ++s4_signals; call(c, stub("ThreadManForUser", kSignalSema), signaller, sema, 1u); });
    const std::uint32_t start = g_next_code;
    const std::uint32_t ns = guest_string("sema"), nw = guest_string("waiter"), nsg = guest_string("signaller");
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateSema), start + 4u, ns, 0u, 0u, 1u); });
    block([=](AllegrexContext &c) { sema = c.gpr[2]; call(c, stub("ThreadManForUser", kCreateThread), start + 8u, nsg, signaller, 40u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 12u, c.gpr[2]); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kCreateThread), start + 16u, nw, waiter, 20u, 0x1000u); });
    block([=](AllegrexContext &c) { call(c, stub("ThreadManForUser", kStartThread), start + 20u, c.gpr[2]); });
    block([=](AllegrexContext &c) { c.pc = 0u; c.set_gpr(31u, 0u); });
    return start;
}

// --- Scenario 5: frame dumps. A framebuffer in VRAM with a test pattern, a
// few vblank waits, PSPRECOMP_FRAME_DUMP_DIR set: a 480x272 PPM must appear
// with the pattern's colors.
int s5_frames;
std::string g_dump_dir;

std::uint32_t build_s5() {
    s5_frames = 0;
    // 8888 framebuffer at the start of VRAM, stride 512: left half red, right half blue.
    GAME_NS::display_state.frame_buffer = 0x04000000u;
    GAME_NS::display_state.buffer_width = 512u;
    GAME_NS::display_state.pixel_format = 3u;
    for (std::uint32_t y = 0; y < 272u; ++y)
        for (std::uint32_t x = 0; x < 480u; ++x)
            g_rt->memory().store32(0x04000000u + (y * 512u + x) * 4u, x < 240u ? 0xFF0000FFu : 0xFFFF0000u);
    const std::uint32_t loop = g_next_code;
    block([=](AllegrexContext &c) {
        if (++s5_frames > 3) { call(c, stub("Test", 1u), loop); return; }
        call(c, stub("sceDisplay", kVblank), loop); });
    return loop;   // runs on module_start itself
}

bool check_s5(const std::string &stop) {
    namespace fs = std::filesystem;
    std::string first;
    if (fs::exists(g_dump_dir))
        for (const auto &e : fs::directory_iterator(g_dump_dir))
            if (e.path().extension() == ".ppm") { first = e.path().string(); break; }
    if (first.empty()) { std::printf("      no .ppm in %s\n", g_dump_dir.c_str()); return false; }
    std::FILE *f = std::fopen(first.c_str(), "rb");
    if (!f) return false;
    char magic[3]{}; int w = 0, h = 0, maxv = 0;
    const int got = std::fscanf(f, "%2s %d %d %d", magic, &w, &h, &maxv);
    std::fgetc(f);
    unsigned char left[3]{}, right[3]{};
    std::fread(left, 1, 3, f);                       // pixel (0,0)
    std::fseek(f, (479 - 1) * 3, SEEK_CUR);          // to pixel (479,0)
    std::fread(right, 1, 3, f);
    std::fclose(f);
    std::printf("      %s: %s %dx%d, left=(%d,%d,%d) right=(%d,%d,%d)\n", fs::path(first).filename().string().c_str(),
                magic, w, h, left[0], left[1], left[2], right[0], right[1], right[2]);
    return stop == "test done" && got == 4 && std::string(magic) == "P6" && w == 480 && h == 272 &&
           left[0] == 255 && left[2] == 0 && right[0] == 0 && right[2] == 255;
}

// --- Scenario 6: real GE (host-shared/ge_display.cpp + VCS rasterizer). A
// display list sets an 8888 framebuffer at VRAM 0x04000000 (stride 512) and
// draws one green through-mode sprite (100,50)-(200,150), then FINISH/END. A
// finish callback registered with sceGeSetCallback must run as guest code with
// a0 = FINISH token, a1 = its argument, and the thread must then resume past
// sceGeListEnQueue with the list id in v0.
int s6_callback_calls;
std::uint32_t s6_callback_a0, s6_callback_a1, s6_enqueue_v0;
std::uint32_t s6_green_inside, s6_corner;

std::uint32_t build_s6() {
    s6_callback_calls = 0;
    s6_callback_a0 = s6_callback_a1 = s6_enqueue_v0 = 0u;
    auto &mem = g_rt->memory();
    for (std::uint32_t i = 0; i < 512u * 272u; ++i) mem.store32(0x04000000u + i * 4u, 0u);   // clear VRAM
    const std::uint32_t list = 0x08D00000u, verts = 0x08D10000u, cbdata = 0x08D20000u;
    const std::uint32_t words[] = {
        0x9C000000u,                                  // FBP low 24 bits: VRAM offset 0
        0x9D000000u | (0x04u << 16u) | 512u,          // FBW 512
        0xD2000003u,                                  // PSM 8888
        0xD4000000u,                                  // scissor (0,0)
        0xD5000000u | (271u << 10u) | 479u,           //   to (479,271)
        0x15000000u, 0x16000000u | (271u << 10u) | 479u,   // region
        0x12000000u | 0x800000u | (7u << 2u) | (2u << 7u), // VTYPE: through, color 8888, pos s16
        0x10000000u | (((verts >> 24u) & 0xFu) << 16u),   // BASE
        0x01000000u | (verts & 0x00FFFFFFu),          // VADDR
        0x04000000u | (6u << 16u) | 2u,               // PRIM sprites, 2 vertices
        0x0F00ABCDu,                                  // FINISH, token 0xABCD
        0x0C000000u,                                  // END
    };
    for (std::size_t i = 0; i < std::size(words); ++i) mem.store32(list + static_cast<std::uint32_t>(i) * 4u, words[i]);
    // Vertex: u32 color (ABGR), s16 x, y, z, padding -> 12 bytes.
    const auto vertex = [&](std::uint32_t at, std::int16_t x, std::int16_t y) {
        mem.store32(at, 0xFF00FF00u);                 // opaque green
        mem.store16(at + 4u, static_cast<std::uint16_t>(x));
        mem.store16(at + 6u, static_cast<std::uint16_t>(y));
        mem.store16(at + 8u, 0u);
        mem.store16(at + 10u, 0u);
    };
    vertex(verts, 100, 50);
    vertex(verts + 12u, 200, 150);

    // Finish callback (guest code): record a0/a1, return to ra (0x4 trampoline).
    const std::uint32_t finish_fn = g_next_code;
    block([=](AllegrexContext &c) { ++s6_callback_calls; s6_callback_a0 = c.gpr[4]; s6_callback_a1 = c.gpr[5]; c.pc = c.gpr[31]; });
    mem.store32(cbdata + 0u, 0u);                     // signal function: none
    mem.store32(cbdata + 4u, 0u);
    mem.store32(cbdata + 8u, finish_fn);
    mem.store32(cbdata + 12u, 0x1234u);

    const std::uint32_t start = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("sceGe_user", 0xA4FC06A4u), start + 4u, cbdata); });   // SetCallback
    block([=](AllegrexContext &c) { call(c, stub("sceGe_user", 0xAB49E76Au), start + 8u, list, 0u, c.gpr[2], 0u); });
    block([=](AllegrexContext &c) {
        s6_enqueue_v0 = c.gpr[2];
        s6_green_inside = g_rt->memory().load32(0x04000000u + (100u * 512u + 150u) * 4u);
        s6_corner = g_rt->memory().load32(0x04000000u + (10u * 512u + 10u) * 4u);
        call(c, stub("Test", 1u), start + 8u);
    });
    return start;
}

bool check_s6(const std::string &stop) {
    const auto &st = psphost::ge_display_stats();
    std::printf("      lists=%llu commands=%llu prims=%llu callbacks=%d (a0=%08X a1=%08X) v0=%08X pixel(150,100)=%08X pixel(10,10)=%08X\n",
                static_cast<unsigned long long>(st.lists_completed), static_cast<unsigned long long>(st.commands),
                static_cast<unsigned long long>(st.primitives), s6_callback_calls, s6_callback_a0, s6_callback_a1,
                s6_enqueue_v0, s6_green_inside, s6_corner);
    return stop == "test done" && st.lists_completed == 1u && s6_callback_calls == 1 &&
           s6_callback_a0 == 0xABCDu && s6_callback_a1 == 0x1234u && (s6_enqueue_v0 & 0xFF000000u) == 0x35000000u &&
           (s6_green_inside & 0x00FFFFFFu) == 0x0000FF00u && (s6_corner & 0x00FFFFFFu) == 0u;
}

// --- Scenario 7: vblank interrupt handlers (host-shared/interrupts.cpp). The
// game registers a handler for interrupt 30 (sceKernelRegisterSubIntrHandler +
// EnableSubIntr) that increments a counter; Main loops "wait for vblank until
// the counter reaches 5" (PW's frame limiter, 0x0887B6E4). Before the fix the
// handler never ran and Main spun until the dispatch limit.
int s7_handler_calls, s7_loops;
std::uint32_t s7_handler_a0 = 0xFFFFFFFFu, s7_handler_a1;

std::uint32_t build_s7() {
    s7_handler_calls = s7_loops = 0;
    constexpr std::uint32_t counter = 0x08D30000u;
    g_rt->memory().store32(counter, 0u);
    const std::uint32_t handler = g_next_code;
    block([=](AllegrexContext &c) {
        ++s7_handler_calls; s7_handler_a0 = c.gpr[4]; s7_handler_a1 = c.gpr[5];
        g_rt->memory().store32(counter, g_rt->memory().load32(counter) + 1u);
        c.pc = c.gpr[31]; });
    const std::uint32_t start = g_next_code;
    block([=](AllegrexContext &c) { call(c, stub("InterruptManager", 0xCA04A2B9u), start + 4u, 30u, 0u, handler, 0x77u); });
    block([=](AllegrexContext &c) { call(c, stub("InterruptManager", 0xFB8E22ECu), start + 8u, 30u, 0u); });
    block([=](AllegrexContext &c) {                       // loop: counter < 5 ? wait : done
        if (++s7_loops > 1000) { call(c, stub("Test", 1u), start + 8u); return; }
        if (g_rt->memory().load32(counter) >= 5u) { call(c, stub("Test", 1u), start + 8u); return; }
        call(c, stub("sceDisplay", kVblank), start + 8u); });
    return start;
}

} // namespace

int main() {
    int failed = 0;
    failed += !run_scenario("S2b pattern: Main keeps running while draw sleeps and Stream delays", build_s1,
        [](const std::string &stop) {
            std::printf("      main frames=%d draw wakes=%d stream loops=%d\n", s1_main_frames, s1_draw_wakes, s1_stream_loops);
            return stop == "test done" && s1_main_frames >= 300 && s1_draw_wakes >= 25 && s1_stream_loops >= 10;
        });
    failed += !run_scenario("busy semaphore ping-pong doesn't starve a delayed thread", build_s2,
        [](const std::string &stop) {
            std::printf("      ping=%d pong=%d ticks=%d\n", s2_ping, s2_pong, s2_ticks);
            return stop == "test done" && s2_ping >= 5000 && s2_ticks >= 20;
        });
    failed += !run_scenario("a sleeper with no waker ends in a deadlock stop", build_s3,
        [](const std::string &stop) { return stop.find("deadlock") != std::string::npos; });
    failed += !run_scenario("plain WaitSema blocks until SignalSema and returns 0", build_s4,
        [](const std::string &stop) {
            std::printf("      waits ok=%d errors=%d signals=%d\n", s4_waits_ok, s4_waits_bad, s4_signals);
            return stop == "test done" && s4_waits_ok >= 50 && s4_waits_bad == 0;
        });
    {
        namespace fs = std::filesystem;
        g_dump_dir = (fs::temp_directory_path() / "psp_scheduler_test_frames").string();
        fs::remove_all(g_dump_dir);
        fs::create_directories(g_dump_dir);
#ifdef _WIN32
        _putenv_s("PSPRECOMP_FRAME_DUMP_DIR", g_dump_dir.c_str());
#else
        setenv("PSPRECOMP_FRAME_DUMP_DIR", g_dump_dir.c_str(), 1);
#endif
        failed += !run_scenario("vblank writes a 480x272 frame dump with the right colors", build_s5, check_s5);
        fs::remove_all(g_dump_dir);
    }
    failed += !run_scenario("GE draws a sprite into VRAM and runs the finish callback", build_s6, check_s6);
    failed += !run_scenario("vblank interrupt handler runs each vblank (frame-limiter loop ends)", build_s7,
        [](const std::string &stop) {
            std::printf("      handler calls=%d (a0=%u a1=0x%X) loop passes=%d counter=%u\n", s7_handler_calls,
                        s7_handler_a0, s7_handler_a1, s7_loops, g_rt->memory().load32(0x08D30000u));
            return stop == "test done" && s7_handler_calls == 5 && s7_handler_a0 == 0u && s7_handler_a1 == 0x77u &&
                   s7_loops <= 10;
        });
    std::printf("%s\n", failed == 0 ? "ALL PASSED" : "FAILURES");
    return failed == 0 ? 0 : 1;
}
