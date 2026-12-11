// Which Live binary this process is: the shim's address-based fixes are made
// for exact builds and choose their addresses (or stay off) by this.
#pragma once
#include <cstdint>
#include <type_traits>

enum class LiveBuild { Unknown, Live12_4_7, Live11_3_43, Live12_4_16, Live12_4_17 };

// From the GNU build ID of the main program (its PT_NOTE), read once.
LiveBuild liveBuild();

// Live 12.4.17 (Push 3 2.4.17) is Live 12.4.16 built again with one function changed:
// VST3 plug-in creation (12.4.16 0x3dc24a0-0x3dc2ac0, 50 bytes shorter). The code after it
// moved down by 0x30 bytes (by 0x20 from 0x69d8540, where padding takes up the
// difference, and not at all from 0x69d94c0); the data did not move. The shim runs
// 12.4.17 on its 12.4.16 code path, with the 12.4.16 code addresses moved by this.
// An address inside the changed function has no counterpart: 0 (no fix uses one).
constexpr uintptr_t live12417FromLive12416(uintptr_t a)
{
    return a < 0x3dc24a0 ? a
           : a < 0x3dc2ac0 ? 0
           : a < 0x69d8540 ? a - 0x30
           : a < 0x69d94c0 ? a - 0x20
                            : a;
}

// Live 12.4.16 or 12.4.17: the builds that share 12.4.16's addresses (moved for 12.4.17).
inline bool live1216()
{
    return liveBuild() == LiveBuild::Live12_4_16 || liveBuild() == LiveBuild::Live12_4_17;
}

// A Live 12.4.16 address for the running build: moved on 12.4.17, as it is otherwise.
inline uintptr_t live1216Address(uintptr_t a)
{
    return liveBuild() == LiveBuild::Live12_4_17 ? live12417FromLive12416(a) : a;
}

// Live 12 (12.4.7, 12.4.16 or 12.4.17): the builds whose fixes share one code path.
inline bool live12()
{
    return liveBuild() == LiveBuild::Live12_4_7 || live1216();
}

// The address for the running build: a12 on Live 12.4.7, a11 on Live 11.3.43,
// a1216 on Live 12.4.16 (moved on 12.4.17), 0 (feature off) otherwise or when that
// build has no such address.
inline uintptr_t liveAddress(uintptr_t a12, uintptr_t a11, uintptr_t a1216)
{
    switch (liveBuild()) {
    case LiveBuild::Live12_4_7: return a12;
    case LiveBuild::Live11_3_43: return a11;
    case LiveBuild::Live12_4_16: return a1216;
    case LiveBuild::Live12_4_17: return live12417FromLive12416(a1216);
    default: return 0;
    }
}

// The 12.4.7 or 12.4.16 value of a Live 12 constant (12.4.16's on 12.4.17 too). A
// uintptr_t is taken for an address and moved on 12.4.17; small numbers (offsets,
// sizes) are below the moved range and stay as they are. Tables of the shim's own
// (pointers) are picked as they are: their Live addresses go through live1216Address.
template <typename T> inline T live12Pick(T a1247, T a12416)
{
    if constexpr (std::is_same_v<T, uintptr_t>)
        return live1216() ? live1216Address(a12416) : a1247;
    else
        return live1216() ? a12416 : a1247;
}
