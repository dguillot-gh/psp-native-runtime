#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
}

int main(int argc, char **argv) {
    if (argc < 3 || argc > 4) {
        std::cerr << "Usage: PSPBringup <decrypted-elf> <disc-root> [max-dispatches]\n";
        return 2;
    }
    try {
        const std::filesystem::path elf_path = argv[1];
        const std::filesystem::path disc_root = argv[2];
        const std::uint64_t max_dispatches = argc == 4
            ? std::stoull(argv[3], nullptr, 0)
            : 1'000'000u;

        const auto elf = psprecomp::Elf32Image::from_file(elf_path);
        psprecomp::Runtime runtime;
        runtime.set_game_root(disc_root);
        const auto relocations = elf.load_and_relocate(
            runtime.memory(), psprecomp::kDefaultPspUserLoadBase);
        const auto module = elf.find_module_info(
            runtime.memory(), psprecomp::kDefaultPspUserLoadBase);
        if (!module) throw std::runtime_error("PSP module info not found after relocation");

        psprecomp::register_generated_functions(runtime);
        runtime.cpu().set_gpr(28u, module->gp);
        runtime.cpu().set_gpr(29u, 0x09FFF000u);
        runtime.cpu().set_gpr(31u, 0u);

        std::cout << "PSP generic bring-up harness\n"
                  << "ELF:          " << elf_path.string() << "\n"
                  << "Disc root:    " << disc_root.string() << "\n"
                  << "Module:       " << module->name << "\n"
                  << "Entry:        " << psprecomp::hex32(elf.runtime_entry()) << "\n"
                  << "GP:           " << psprecomp::hex32(module->gp) << "\n"
                  << "Relocations:  " << relocations.total << " (invalid " << relocations.invalid
                  << ", unsupported " << relocations.unsupported << ")\n"
                  << "AOT functions: " << runtime.function_count() << "\n"
                  << "Dispatch cap: " << max_dispatches << "\n";

        runtime.run(elf.runtime_entry(), max_dispatches);
        std::cout << "Runtime stop: " << runtime.stop_reason() << "\n";
        runtime.report_hle_histogram();
        return runtime.stop_reason().starts_with("Missing HLE import ") ? 3 : 0;
    } catch (const std::exception &error) {
        std::cerr << "PSP bring-up failed: " << error.what() << "\n";
        return 1;
    }
}
