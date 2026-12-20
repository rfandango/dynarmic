/* This file is part of the dynarmic project.
 * SPDX-License-Identifier: 0BSD
 */

#include <mcl/macro/architecture.hpp>

#if defined(MCL_ARCHITECTURE_ARM64) && defined(__linux__)

#    include <cstddef>
#    include <map>
#    include <optional>
#    include <span>
#    include <vector>

#    include <catch2/catch_test_macros.hpp>
#    include <catch2/generators/catch_generators.hpp>
#    include <sys/mman.h>

#    include "./testenv.h"
#    include "dynarmic/interface/code_cache.h"

using namespace Dynarmic;

namespace {

class SvcTestEnv final : public ArmTestEnv {
public:
    size_t svcs = 0;
    void CallSVC(u32) override { svcs++; }
};

class TestCodeCache final : public CodeCache {
public:
    size_t stored = 0;

    std::span<const std::byte> Lookup(u64 location, size_t index) override {
        const auto& of_location = blocks[location];
        if (index >= of_location.size()) {
            return {};
        }
        return of_location[of_location.size() - 1 - index];
    }
    void Store(u64 location, std::span<const std::byte> block) override {
        stored++;
        blocks[location].emplace_back(block.begin(), block.end());
    }
    std::optional<u64> PointerToId(u64) override { return std::nullopt; }
    std::optional<u64> IdToPointer(u64) override { return std::nullopt; }

private:
    std::map<u64, std::vector<std::vector<std::byte>>> blocks;
};

/// Address space for the guest with nothing in it: 4 GiB at a multiple of that, and the guard
/// before and after it that direct translation asks for
class EmptyAddressSpace {
public:
    static constexpr size_t GUARD = 1024 * 1024;

    EmptyAddressSpace() {
        memory = mmap(nullptr, RESERVED, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
        REQUIRE(memory != MAP_FAILED);
    }
    ~EmptyAddressSpace() { munmap(memory, RESERVED); }

    std::uintptr_t Base() const {
        return (reinterpret_cast<std::uintptr_t>(memory) + GUARD + SIZE - 1) & ~(SIZE - 1);
    }

private:
    static constexpr size_t SIZE = size_t{1} << 32;
    static constexpr size_t RESERVED = 2 * SIZE + 2 * GUARD;
    void* memory;
};

void RunSvc(CodeCache& cache, const EmptyAddressSpace& space, bool tables) {
    SvcTestEnv env;
    env.code_mem = {
        0xef000001,  // svc #1
        0xeafffffe,  // b +#0
    };

    A32::UserConfig config{&env};
    config.code_cache = &cache;
    config.fastmem_pointer = space.Base();
    config.fastmem_guard_size = EmptyAddressSpace::GUARD;
    config.pin_guest_registers = true;
    config.write_into_guest_registers = true;
    config.guest_flags_in_host_flags = true;
    config.fp_status_in_host = true;
    config.pin_guest_fp_registers = true;
    config.look_up_blocks_in_place = true;
    config.translate_directly = true;
    config.tables_of_code_by_address = tables;

    A32::Jit jit{config};
    jit.SetCpsr(0x000001d0);  // User-mode
    env.ticks_left = 10;
    jit.Run();

    REQUIRE(env.svcs == 1);
    REQUIRE(jit.Regs()[15] == 4);
}

}  // namespace

// Whether there is a table of code by address is found out when a recompiler is made (there may be
// no room for one), so recompilers with the same configuration can differ in it. Their blocks do
// too: with a table, where to look for whether to stop is read from the stack, where nothing has
// put it without one.
TEST_CASE("arm: stored blocks are not shared between recompilers with and without tables of code", "[arm][A32][code_cache]") {
    const EmptyAddressSpace space;
    const bool first = GENERATE(true, false);
    TestCodeCache cache;

    RunSvc(cache, space, first);
    const size_t stored_by_first = cache.stored;
    REQUIRE(stored_by_first > 0);

    // One of the same kind takes the blocks that are there
    RunSvc(cache, space, first);
    REQUIRE(cache.stored == stored_by_first);

    // One of the other kind makes its own
    RunSvc(cache, space, !first);
    CHECK(cache.stored > stored_by_first);
}

#endif
