// Tests for the metadata headers (header + source build; on by default, switched off with
// ENGRAM_DISABLE_METADATA): the in-arena header written before every push, the untyped
// pop() it makes possible, the user-defined bytes, and the untyped / typed iterators that
// walk the headers.
//
// engram.h must be included before any CppUTest header: CppUTest's leak detector
// defines a `new` macro that would otherwise rewrite the library's placement-new
// expressions.
#include "engram.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <vector>

#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include <CppUTest/CommandLineTestRunner.h>
#include <CppUTest/TestHarness.h>

using engram::arena;
using engram::memory_source;
namespace flags = engram::flags;

// The suite is meaningless without the headers; keep one unconditional test so a
// build with ENGRAM_DISABLE_METADATA reports a failure instead of "no tests".
#ifndef ENGRAM_ENABLE_METADATA
TEST_GROUP(Configuration)
{
};

TEST(Configuration, MetadataIsEnabled)
{
    FAIL("test_metadata.cpp has to be built with the metadata headers (the default)");
}
#else

namespace {

constexpr std::size_t kAlign = alignof(std::max_align_t);
constexpr std::size_t kS = ENGRAM_METADATA_SIZE_BYTES;
constexpr std::size_t kGuardSz = engram::detail::overwrite_guard_sz;

using size_field = std::conditional_t<kS == 8, std::uint64_t, std::uint32_t>;
constexpr size_field kNone = static_cast<size_field>(-1);

constexpr std::size_t aligned(std::size_t n)
{
    return (n + (kAlign - 1)) & ~(kAlign - 1);
}

// Name bytes (NUL included) the header should hold for T.
template <typename T>
std::size_t name_bytes()
{
#ifdef ENGRAM_HAS_RTTI
    return std::strlen(typeid(T).name()) + 1;
#else
    return 0;
#endif
}

// Header size the documented layout adds up to: 2 + 2 + size + previous + 8 user bytes,
// then the optional count / destructor / name, padded to the maximum alignment.
std::size_t expected_header(std::size_t name_len, bool array, bool destructor)
{
    return aligned(4 + 2 * kS + 8 + (array ? kS : 0) + (destructor ? 8 : 0) + name_len);
}

template <typename V>
V read_at(const std::byte* base, std::size_t offset)
{
    V value;
    std::memcpy(&value, base + offset, sizeof(V));
    return value;
}

struct Tracked
{
    static int constructed;
    static int destroyed;

    int value;

    explicit Tracked(int v = 0) : value(v) { ++constructed; }
    ~Tracked() { ++destroyed; }

    static void reset() { constructed = destroyed = 0; }
};

int Tracked::constructed = 0;
int Tracked::destroyed = 0;

struct alignas(alignof(std::max_align_t)) Wide
{
    unsigned char bytes[40];
};

struct Boom : std::runtime_error
{
    Boom() : std::runtime_error("boom") {}
};

// Throws out of the constructor on the `throw_at`-th attempt.
struct Fragile
{
    static int attempts;
    static int live;
    static int throw_at;

    int value;

    Fragile() : Fragile(0) {}

    explicit Fragile(int v) : value(v)
    {
        if (attempts++ == throw_at)
            throw Boom{};
        ++live;
    }

    ~Fragile() { --live; }

    static void reset(int at = -1) { attempts = 0; live = 0; throw_at = at; }
};

int Fragile::attempts = 0;
int Fragile::live = 0;
int Fragile::throw_at = -1;

bool all_equal(const std::byte* start, std::size_t size, unsigned char value)
{
    for (std::size_t i = 0; i < size; ++i)
        if (std::to_integer<unsigned char>(start[i]) != value)
            return false;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Header layout
// ---------------------------------------------------------------------------
TEST_GROUP(Layout)
{
};

TEST(Layout, TheFirstHeaderStartsTheArena)
{
    auto a = arena::heap(4096);
    auto& value = a.push<int>(42);
    auto base = a.data().data();
    auto info = a.iterator().peek();

    UNSIGNED_LONGS_EQUAL(info.header_size, read_at<std::uint16_t>(base, 0));
    UNSIGNED_LONGS_EQUAL(0, read_at<std::uint16_t>(base, 2) & ~(std::uint16_t)7);   // only the defined flag bits
    CHECK_TRUE(read_at<size_field>(base, 4) == sizeof(int));
    CHECK_TRUE(read_at<size_field>(base, 4 + kS) == kNone);                          // no previous header
    CHECK_TRUE(read_at<std::uint64_t>(base, 4 + 2 * kS) == 0);                        // user data starts at zero
    CHECK_TRUE(reinterpret_cast<std::byte*>(&value) == base + info.header_size);
    UNSIGNED_LONGS_EQUAL(info.header_size + aligned(sizeof(int)), a.used());
}

TEST(Layout, HeadersChainBackThroughPreviousOffsets)
{
    auto a = arena::heap(4096);
    auto base = a.data().data();

    (void)a.push<int>(1);
    auto second_at = a.used();
    (void)a.push<double>(2.0);
    auto third_at = a.used();
    (void)a.push<short>(static_cast<short>(3));

    CHECK_TRUE(read_at<size_field>(base, 4 + kS) == kNone);
    CHECK_TRUE(read_at<size_field>(base + second_at, 4 + kS) == 0);
    CHECK_TRUE(read_at<size_field>(base + third_at, 4 + kS) == second_at);
}

TEST(Layout, PayloadsStayMaximallyAligned)
{
    auto a = arena::heap(4096);

    auto& c = a.push<char>('x');
    auto& wide = a.push<Wide>();
    auto bytes = a.push_array<char>(3);
    auto text = a.push_string(std::string_view{ "abc" });
    auto& tracked = a.push<Tracked>(1);

    UNSIGNED_LONGS_EQUAL(0, reinterpret_cast<std::uintptr_t>(&c) % kAlign);
    UNSIGNED_LONGS_EQUAL(0, reinterpret_cast<std::uintptr_t>(&wide) % kAlign);
    UNSIGNED_LONGS_EQUAL(0, reinterpret_cast<std::uintptr_t>(bytes.data()) % kAlign);
    UNSIGNED_LONGS_EQUAL(0, reinterpret_cast<std::uintptr_t>(text.data()) % kAlign);
    UNSIGNED_LONGS_EQUAL(0, reinterpret_cast<std::uintptr_t>(&tracked) % kAlign);

    Tracked::reset();
}

TEST(Layout, AScalarHeaderRecordsItsTypeAndSize)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);

    auto info = a.iterator().peek();

    UNSIGNED_LONGS_EQUAL(sizeof(int), info.size);
    UNSIGNED_LONGS_EQUAL(1, info.count);
    CHECK_FALSE(info.is_array);
    CHECK_FALSE(info.is_string);
    CHECK_FALSE(info.has_destructor);
    CHECK_TRUE(info.user_data == 0);
    UNSIGNED_LONGS_EQUAL(expected_header(name_bytes<int>(), false, false), info.header_size);
}

TEST(Layout, AnArrayHeaderHoldsTheElementCount)
{
    auto a = arena::heap(4096);
    auto base = a.data().data();
    auto span = a.push_array<double>(5);

    auto info = a.iterator().peek();

    CHECK_TRUE(info.is_array);
    CHECK_FALSE(info.is_string);
    UNSIGNED_LONGS_EQUAL(5, info.count);
    UNSIGNED_LONGS_EQUAL(5 * sizeof(double), info.size);
    UNSIGNED_LONGS_EQUAL(expected_header(name_bytes<double>(), true, false), info.header_size);
    CHECK_TRUE(read_at<size_field>(base, 4 + 2 * kS + 8) == 5);
    CHECK_TRUE(reinterpret_cast<std::byte*>(span.data()) == info.data);
    UNSIGNED_LONGS_EQUAL(info.header_size + aligned(5 * sizeof(double) + kGuardSz), a.used());
}

TEST(Layout, FixedSizeArraysAreArraysToo)
{
    auto a = arena::heap(4096);
    auto span = a.push_array<4, short>();
    (void)span;

    auto info = a.iterator().peek();

    CHECK_TRUE(info.is_array);
    UNSIGNED_LONGS_EQUAL(4, info.count);
}

TEST(Layout, AStringHeaderIsFlaggedAndCountsCharactersWithoutTheTerminator)
{
    auto a = arena::heap(4096);
    auto text = a.push_string(std::string_view{ "engram" });
    (void)text;

    auto info = a.iterator().peek();

    CHECK_TRUE(info.is_array);
    CHECK_TRUE(info.is_string);
    UNSIGNED_LONGS_EQUAL(6, info.count);
    UNSIGNED_LONGS_EQUAL(7 * sizeof(char), info.size);   // the NUL terminator is part of the payload
}

TEST(Layout, NonTrivialTypesCarryADestructor)
{
    Tracked::reset();
    auto a = arena::heap(4096);

    (void)a.push<Tracked>(1);
    auto scalar = a.reverse_iterator().peek();
    CHECK_TRUE(scalar.has_destructor);
    UNSIGNED_LONGS_EQUAL(expected_header(name_bytes<Tracked>(), false, true), scalar.header_size);

    auto span = a.push_array<Tracked>(3, 2);
    (void)span;
    auto array = a.reverse_iterator().peek();
    CHECK_TRUE(array.has_destructor);
    UNSIGNED_LONGS_EQUAL(expected_header(name_bytes<Tracked>(), true, true), array.header_size);

    (void)a.push<int>(1);
    CHECK_FALSE(a.reverse_iterator().peek().has_destructor);

    a.reset();   // reset runs no destructors
    Tracked::reset();
}

TEST(Layout, TheTypeNameIsTheRttiName)
{
    auto a = arena::heap(4096);
    (void)a.push<Tracked>(1);
    (void)a.push<int>(2);

    auto it = a.iterator();
#ifdef ENGRAM_HAS_RTTI
    STRCMP_EQUAL(typeid(Tracked).name(), it.peek().type_name);
    it.skip();
    STRCMP_EQUAL(typeid(int).name(), it.peek().type_name);
#else
    POINTERS_EQUAL(nullptr, it.peek().type_name);
    it.skip();
    POINTERS_EQUAL(nullptr, it.peek().type_name);
#endif
    Tracked::reset();
}

// ---------------------------------------------------------------------------
// The untyped pop()
// ---------------------------------------------------------------------------
TEST_GROUP(UntypedPop)
{
    void setup() override { Tracked::reset(); }
};

TEST(UntypedPop, PopRewindsASingleObjectAndItsHeader)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(42);
    UNSIGNED_LONGS_EQUAL(1, a.push_depth());

    a.pop();

    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    UNSIGNED_LONGS_EQUAL(0, a.used());
    CHECK_TRUE(a.empty());
#ifndef ENGRAM_DISABLE_TRACKING
    UNSIGNED_LONGS_EQUAL(0, a.count());
#endif
}

TEST(UntypedPop, PopHandlesEveryKindOfPush)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    auto after_value = a.used();
    (void)a.push_array<float>(32);
    auto after_span = a.used();
    (void)a.push_array<8, double>();
    auto after_fixed = a.used();
    (void)a.push_string(std::string_view{ "engram" });
    UNSIGNED_LONGS_EQUAL(4, a.push_depth());

    a.pop();
    UNSIGNED_LONGS_EQUAL(after_fixed, a.used());
    a.pop();
    UNSIGNED_LONGS_EQUAL(after_span, a.used());
    a.pop();
    UNSIGNED_LONGS_EQUAL(after_value, a.used());
    a.pop();

    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
}

TEST(UntypedPop, PopZeroesTheHeaderAndThePayload)
{
    auto a = arena::heap(4096);

    auto span = a.push_array<std::byte>(256);
    std::memset(span.data(), 0x5A, span.size());
    auto extent = a.used();

    a.pop();

    CHECK_TRUE(all_equal(a.data().data(), extent, 0x00));
}

TEST(UntypedPop, NoClearArenasKeepTheReclaimedBytes)
{
    alignas(std::max_align_t) unsigned char storage[1024];
    auto a = arena::adopt(storage, sizeof(storage), flags::no_clear);

    auto span = a.push_array<std::byte>(64);
    std::memset(span.data(), 0x77, span.size());

    a.pop();

    CHECK_TRUE(all_equal(reinterpret_cast<const std::byte*>(span.data()), 64, 0x77));
}

TEST(UntypedPop, PopRunsTheStoredDestructorOfAScalar)
{
    auto a = arena::heap(4096);

    (void)a.push<Tracked>(7);
    LONGS_EQUAL(1, Tracked::constructed);

    a.pop();

    LONGS_EQUAL(1, Tracked::destroyed);
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(UntypedPop, PopRunsTheStoredDestructorOnEveryElementOfAnArray)
{
    auto a = arena::heap(4096);

    auto span = a.push_array<Tracked>(4, 7);
    UNSIGNED_LONGS_EQUAL(4, span.size());
    LONGS_EQUAL(4, Tracked::constructed);

    a.pop();

    LONGS_EQUAL(4, Tracked::destroyed);
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(UntypedPop, TypedPopsKeepTheDepthInStep)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    auto span = a.push_array<int>(4);
    UNSIGNED_LONGS_EQUAL(2, a.push_depth());

    a.pop_array(span);
    UNSIGNED_LONGS_EQUAL(1, a.push_depth());

    a.pop();
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(UntypedPop, TypedPopsDestroyAndReclaimTheHeader)
{
    auto a = arena::heap(4096);

    (void)a.push<Tracked>(1);
    auto text = a.push_string(std::string_view{ "abc" });

    a.pop_string(text);
    a.pop<Tracked>();

    LONGS_EQUAL(1, Tracked::destroyed);
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
#ifndef ENGRAM_DISABLE_TRACKING
    UNSIGNED_LONGS_EQUAL(0, a.count());
#endif
}

TEST(UntypedPop, ThereIsNoLimitOnTheDepth)
{
    auto a = arena::heap(1 << 16);

    for (int i = 0; i < 500; ++i)
        (void)a.push<int>(i);
    UNSIGNED_LONGS_EQUAL(500, a.push_depth());

    for (int i = 0; i < 500; ++i)
        a.pop();

    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(UntypedPop, ResetDropsEveryHeader)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    (void)a.push<double>(2.0);
    a.reset();

    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    CHECK_FALSE(a.iterator().has_next());
    CHECK_FALSE(a.reverse_iterator().has_next());
    CHECK_TRUE(a.user_data() == 0);

    (void)a.push<int>(3);
    UNSIGNED_LONGS_EQUAL(1, a.push_depth());
}

TEST(UntypedPop, WorksOnASlice)
{
    auto parent = arena::heap(4096);
    auto sub = parent.slice(1024, 1024);

    (void)sub.push_array<int>(16);
    UNSIGNED_LONGS_EQUAL(1, sub.push_depth());

    sub.pop();

    UNSIGNED_LONGS_EQUAL(0, sub.used());
    UNSIGNED_LONGS_EQUAL(0, parent.used());
}

TEST(UntypedPop, WorksAcrossAGrownRegionBoundary)
{
    const std::size_t regionSize = 512;
    auto a = arena::create(memory_source::heap, regionSize, flags::expand);

    (void)a.push_array<std::byte>(300);   // fits region 1
    auto first = a.used();
    (void)a.push_array<std::byte>(300);   // does not fit what is left; grows into region 2
    CHECK_TRUE(a.capacity() > regionSize);
    UNSIGNED_LONGS_EQUAL(2, a.push_depth());

    a.pop();
    UNSIGNED_LONGS_EQUAL(first, a.used());
    a.pop();
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
}

TEST(UntypedPop, TypedPopsWorkAcrossAGrownRegionBoundary)
{
    const std::size_t regionSize = 512;
    auto a = arena::create(memory_source::heap, regionSize, flags::expand);

    auto first = a.push_array<std::byte>(300);
    auto second = a.push_array<std::byte>(300);
    CHECK_TRUE(a.capacity() > regionSize);

    a.pop_array(second);
    a.pop_array(first);

    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
}

// ---------------------------------------------------------------------------
// Save / restore: the headers sit in the memory being rewound, so the save stack
// itself needs nothing extra.
// ---------------------------------------------------------------------------
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
TEST_GROUP(SaveRestoreWithMetadata)
{
};

TEST(SaveRestoreWithMetadata, RestoreForgetsThePushesMadeSinceTheSave)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    CHECK_TRUE(a.save());
    (void)a.push_array<int>(4);
    (void)a.push_string(std::string_view{ "abc" });
    UNSIGNED_LONGS_EQUAL(3, a.push_depth());

    CHECK_TRUE(a.restore());

    UNSIGNED_LONGS_EQUAL(1, a.push_depth());
    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    CHECK_FALSE(it.has_next());

    auto reverse = a.reverse_iterator();
    LONGS_EQUAL(1, reverse.next<int>());
    CHECK_FALSE(reverse.has_next());

    a.pop();
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(SaveRestoreWithMetadata, PushesAfterARestoreChainOntoTheSurvivors)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    CHECK_TRUE(a.save());
    (void)a.push<int>(2);
    CHECK_TRUE(a.restore());
    (void)a.push<int>(3);

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    LONGS_EQUAL(3, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(SaveRestoreWithMetadata, RestoreHandlesNestedSavePoints)
{
    auto a = arena::heap(4096);

    CHECK_TRUE(a.save());
    (void)a.push<int>(1);
    CHECK_TRUE(a.save());
    (void)a.push<int>(2);

    CHECK_TRUE(a.restore());
    UNSIGNED_LONGS_EQUAL(1, a.push_depth());
    CHECK_TRUE(a.restore());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    CHECK_FALSE(a.iterator().has_next());
}

TEST(SaveRestoreWithMetadata, RestoreUnwindsAcrossGrownRegions)
{
    const std::size_t regionSize = 256;
    auto a = arena::create(memory_source::heap, regionSize, flags::expand);

    (void)a.push<int>(-1);
    CHECK_TRUE(a.save());
    for (int i = 0; i < 20; ++i)
        (void)a.push<int>(i);
    CHECK_TRUE(a.capacity() > regionSize);
    UNSIGNED_LONGS_EQUAL(21, a.push_depth());

    CHECK_TRUE(a.restore());

    UNSIGNED_LONGS_EQUAL(1, a.push_depth());
    auto it = a.iterator();
    LONGS_EQUAL(-1, it.next<int>());
    CHECK_FALSE(it.has_next());

    // The grown regions are reused by the next pushes, and the chain stays intact.
    for (int i = 0; i < 20; ++i)
        (void)a.push<int>(100 + i);
    auto again = a.iterator();
    LONGS_EQUAL(-1, again.next<int>());
    for (int i = 0; i < 20; ++i)
        LONGS_EQUAL(100 + i, again.next<int>());
    CHECK_FALSE(again.has_next());
}
#endif // ENGRAM_DISABLE_SAVE_RESTORE

// ---------------------------------------------------------------------------
// User-defined header bytes
// ---------------------------------------------------------------------------
TEST_GROUP(UserData)
{
};

TEST(UserData, StartsAtZero)
{
    auto a = arena::heap(4096);
    CHECK_TRUE(a.user_data() == 0);

    (void)a.push<int>(1);

    CHECK_TRUE(a.user_data() == 0);
    CHECK_TRUE(a.iterator().peek().user_data == 0);
}

TEST(UserData, TagsTheMostRecentPush)
{
    auto a = arena::heap(4096);

    (void)a.push<int>(1);
    a.set_user_data(11);
    (void)a.push<double>(2.0);
    a.set_user_data(22);

    CHECK_TRUE(a.user_data() == 22);

    auto it = a.iterator();
    CHECK_TRUE(it.peek().user_data == 11);
    (void)it.next<int>();
    CHECK_TRUE(it.peek().user_data == 22);

    a.pop();
    CHECK_TRUE(a.user_data() == 11);
}

TEST(UserData, AllSixtyFourBitsRoundTrip)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);

    a.set_user_data(0xFEDCBA9876543210ull);

    CHECK_TRUE(a.user_data() == 0xFEDCBA9876543210ull);
    CHECK_TRUE(a.iterator().peek().user_data == 0xFEDCBA9876543210ull);
}

TEST(UserData, DoesNotDisturbTheRestOfTheHeader)
{
    auto a = arena::heap(4096);
    auto span = a.push_array<int>(6);
    auto before = a.iterator().peek();

    a.set_user_data(~0ull);
    auto after = a.iterator().peek();

    UNSIGNED_LONGS_EQUAL(before.size, after.size);
    UNSIGNED_LONGS_EQUAL(before.count, after.count);
    UNSIGNED_LONGS_EQUAL(before.header_size, after.header_size);
    CHECK_TRUE(after.data == reinterpret_cast<std::byte*>(span.data()));
}

TEST(UserData, SettingItOnAnEmptyArenaDoesNothing)
{
    auto a = arena::heap(4096);

    a.set_user_data(5);

    UNSIGNED_LONGS_EQUAL(0, a.used());
    CHECK_TRUE(a.user_data() == 0);
    (void)a.push<int>(1);
    CHECK_TRUE(a.user_data() == 0);
}

// ---------------------------------------------------------------------------
// Iterators
// ---------------------------------------------------------------------------
TEST_GROUP(Iteration)
{
    void setup() override { Tracked::reset(); }
};

TEST(Iteration, AnEmptyArenaHasNothingToVisit)
{
    auto a = arena::heap(4096);

    auto forward = a.iterator();
    auto reverse = a.reverse_iterator();

    CHECK_FALSE(forward.has_next());
    CHECK_FALSE(reverse.has_next());
    POINTERS_EQUAL(nullptr, forward.peek().data);
}

TEST(Iteration, ForwardVisitsTheOldestPushFirst)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.5);
    (void)a.push<Tracked>(3);
    (void)a.push<short>(static_cast<short>(4));

    auto it = a.iterator();
    CHECK_TRUE(it.has_next());
    LONGS_EQUAL(1, it.next<int>());
    DOUBLES_EQUAL(2.5, it.next<double>(), 0.0001);
    LONGS_EQUAL(3, it.next<Tracked>().value);
    LONGS_EQUAL(4, it.next<short>());
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, ReverseVisitsTheNewestPushFirst)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.5);
    (void)a.push<Tracked>(3);
    (void)a.push<short>(static_cast<short>(4));

    auto it = a.reverse_iterator();
    CHECK_TRUE(it.has_next());
    LONGS_EQUAL(4, it.next<short>());
    LONGS_EQUAL(3, it.next<Tracked>().value);
    DOUBLES_EQUAL(2.5, it.next<double>(), 0.0001);
    LONGS_EQUAL(1, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, NextHandsBackTheStoredObjectsThemselves)
{
    auto a = arena::heap(4096);
    auto& pushed = a.push<int>(5);

    auto it = a.iterator();
    auto& visited = it.next<int>();

    CHECK_TRUE(&pushed == &visited);
    visited = 9;
    LONGS_EQUAL(9, pushed);
}

TEST(Iteration, ArraysAndStringsAreOneEntryEach)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    auto floats = a.push_array<float>(4);
    for (std::size_t i = 0; i < floats.size(); ++i)
        floats[i] = static_cast<float>(i);
    (void)a.push_string(std::string_view{ "engram" });
    (void)a.push<int>(2);

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());

    auto info = it.peek();
    CHECK_TRUE(info.is_array);
    auto span = it.next_array<float>();
    UNSIGNED_LONGS_EQUAL(4, span.size());
    CHECK_TRUE(span.data() == floats.data());

    auto text = it.next_array<char>();
    CHECK_TRUE(std::string_view(text.data(), text.size()) == "engram");

    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, NextOnAnArrayReturnsItsFirstElement)
{
    auto a = arena::heap(4096);
    auto ints = a.push_array<int>(3);
    ints[0] = 10;
    ints[1] = 20;
    ints[2] = 30;

    auto it = a.iterator();
    LONGS_EQUAL(10, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, NextArrayOnAScalarIsASpanOfOne)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(8);

    auto span = a.iterator().next_array<int>();

    UNSIGNED_LONGS_EQUAL(1, span.size());
    LONGS_EQUAL(8, span[0]);
}

TEST(Iteration, PeekDescribesTheNextPushWithoutAdvancing)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.0);

    auto it = a.iterator();
    auto first = it.peek();
    auto again = it.peek();

    CHECK_TRUE(first.data == again.data);
    UNSIGNED_LONGS_EQUAL(sizeof(int), first.size);
    (void)it.next<int>();
    UNSIGNED_LONGS_EQUAL(sizeof(double), it.peek().size);
}

TEST(Iteration, SkipMovesPastAPushWithoutReadingIt)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<int>(2);

    auto it = a.iterator();
    it.skip();

    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());
    it.skip();   // nothing left: harmless
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, CoversASlice)
{
    auto parent = arena::heap(4096);
    auto sub = parent.slice(1024, 1024);
    (void)sub.push<int>(1);
    (void)sub.push<int>(2);

    auto it = sub.iterator();
    LONGS_EQUAL(1, it.next<int>());
    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());
    CHECK_FALSE(parent.iterator().has_next());
}

TEST(Iteration, CoversEveryRegionOfAGrowableArena)
{
    const std::size_t regionSize = 256;
    auto a = arena::create(memory_source::heap, regionSize, flags::expand);

    const int count = 30;
    for (int i = 0; i < count; ++i)
        (void)a.push<int>(i);
    CHECK_TRUE(a.capacity() >= 3 * regionSize);

    auto forward = a.iterator();
    for (int i = 0; i < count; ++i)
    {
        CHECK_TRUE(forward.has_next());
        LONGS_EQUAL(i, forward.next<int>());
    }
    CHECK_FALSE(forward.has_next());

    auto reverse = a.reverse_iterator();
    for (int i = count - 1; i >= 0; --i)
    {
        CHECK_TRUE(reverse.has_next());
        LONGS_EQUAL(i, reverse.next<int>());
    }
    CHECK_FALSE(reverse.has_next());

    for (int i = count - 1; i >= 0; --i)
    {
        LONGS_EQUAL(i, a.reverse_iterator().next<int>());
        a.pop<int>();
    }
    UNSIGNED_LONGS_EQUAL(0, a.used());
}

TEST(Iteration, SeesTheStateOfTheArenaWhenItWasCreated)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<int>(2);
    (void)a.push<int>(3);
    a.pop();

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(Iteration, AnInvalidatedIteratorStopsInsteadOfReadingFreedMemory)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<int>(2);

    auto it = a.reverse_iterator();   // newest first
    (void)it.next<int>();
    a.pop();
    a.pop();                          // the entry the iterator was about to visit is gone

    CHECK_FALSE(it.has_next());
}

#ifdef ENGRAM_HAS_RTTI
TEST(Iteration, TypedIteratorVisitsOnlyItsOwnType)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.5);
    (void)a.push<int>(3);
    (void)a.push<Tracked>(4);
    (void)a.push<int>(5);
    (void)a.push<double>(6.5);

    auto ints = a.iterator<int>();
    CHECK_TRUE(ints.has_next());
    LONGS_EQUAL(1, ints.next());
    CHECK_TRUE(ints.has_next());
    LONGS_EQUAL(3, ints.next());
    CHECK_TRUE(ints.has_next());
    LONGS_EQUAL(5, ints.next());
    CHECK_FALSE(ints.has_next());   // a double is left in the arena, but not an int

    auto doubles = a.iterator<double>();
    DOUBLES_EQUAL(2.5, doubles.next(), 0.0001);
    DOUBLES_EQUAL(6.5, doubles.next(), 0.0001);
    CHECK_FALSE(doubles.has_next());

    auto tracked = a.iterator<Tracked>();
    LONGS_EQUAL(4, tracked.next().value);
    CHECK_FALSE(tracked.has_next());
}

TEST(Iteration, TypedReverseIteratorWalksNewestFirst)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.5);
    (void)a.push<int>(3);
    (void)a.push<double>(4.5);

    auto ints = a.reverse_iterator<int>();
    LONGS_EQUAL(3, ints.next());
    LONGS_EQUAL(1, ints.next());
    CHECK_FALSE(ints.has_next());
}

TEST(Iteration, TypedIteratorWithNoMatchesHasNothingToVisit)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.0);

    CHECK_FALSE(a.iterator<float>().has_next());
    CHECK_FALSE(a.reverse_iterator<float>().has_next());
    CHECK_FALSE(arena::heap(64).iterator<int>().has_next());
}

TEST(Iteration, TypedIteratorMatchesArraysAndStringsOfTheType)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    auto ints = a.push_array<int>(3);
    ints[0] = 7;
    (void)a.push_string(std::string_view{ "hi" });
    (void)a.push<char>('c');

    auto of_int = a.iterator<int>();
    LONGS_EQUAL(1, of_int.next());
    CHECK_TRUE(of_int.peek().is_array);
    auto span = of_int.next_array();
    UNSIGNED_LONGS_EQUAL(3, span.size());
    LONGS_EQUAL(7, span[0]);
    CHECK_FALSE(of_int.has_next());

    auto of_char = a.iterator<char>();
    CHECK_TRUE(of_char.peek().is_string);
    auto text = of_char.next_array();
    CHECK_TRUE(std::string_view(text.data(), text.size()) == "hi");
    CHECK_FALSE(of_char.peek().is_array);
    LONGS_EQUAL('c', of_char.next());
    CHECK_FALSE(of_char.has_next());
}

TEST(Iteration, TypedIteratorSkipsAcrossRegions)
{
    const std::size_t regionSize = 256;
    auto a = arena::create(memory_source::heap, regionSize, flags::expand);

    for (int i = 0; i < 30; ++i)
    {
        if (i % 3 == 0)
            (void)a.push<int>(i);
        else
            (void)a.push<double>(i);
    }
    CHECK_TRUE(a.capacity() > regionSize);

    auto ints = a.iterator<int>();
    for (int i = 0; i < 30; i += 3)
        LONGS_EQUAL(i, ints.next());
    CHECK_FALSE(ints.has_next());

    auto doubles = a.reverse_iterator<double>();
    for (int i = 29; i >= 0; --i)
    {
        if (i % 3 == 0)
            continue;
        DOUBLES_EQUAL(i, doubles.next(), 0.0001);
    }
    CHECK_FALSE(doubles.has_next());
}
#else
TEST(Iteration, WithoutRttiThereIsNoTypeNameToMatch)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);

    POINTERS_EQUAL(nullptr, a.iterator().peek().type_name);
}
#endif

// ---------------------------------------------------------------------------
// Iteration details: independence, direction symmetry, type matching, regions
// ---------------------------------------------------------------------------
namespace {

namespace alpha { struct Item { int v; }; }
namespace beta  { struct Item { int v; }; }

struct Base { int v; };
struct Derived : Base {};

} // namespace

TEST_GROUP(IterationDetails)
{
    void setup() override { Tracked::reset(); }
};

TEST(IterationDetails, CopiesOfAnIteratorAdvanceIndependently)
{
    auto a = arena::heap(4096);
    for (int i = 1; i <= 4; ++i)
        (void)a.push<int>(i);

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    auto copy = it;

    LONGS_EQUAL(2, it.next<int>());
    LONGS_EQUAL(3, it.next<int>());
    LONGS_EQUAL(2, copy.next<int>());      // the copy kept the position it was taken at
    LONGS_EQUAL(4, it.next<int>());
    CHECK_FALSE(it.has_next());
    CHECK_TRUE(copy.has_next());
}

TEST(IterationDetails, SeveralIteratorsCanWalkTheSameArenaAtOnce)
{
    auto a = arena::heap(4096);
    for (int i = 1; i <= 3; ++i)
        (void)a.push<int>(i);

    auto forward = a.iterator();
    auto reverse = a.reverse_iterator();
    auto forward_again = a.iterator();

    LONGS_EQUAL(1, forward.next<int>());
    LONGS_EQUAL(3, reverse.next<int>());
    LONGS_EQUAL(2, forward.next<int>());
    LONGS_EQUAL(1, forward_again.next<int>());
    LONGS_EQUAL(2, reverse.next<int>());
    LONGS_EQUAL(3, forward.next<int>());
    LONGS_EQUAL(1, reverse.next<int>());
    CHECK_FALSE(forward.has_next());
    CHECK_FALSE(reverse.has_next());
    CHECK_TRUE(forward_again.has_next());
}

TEST(IterationDetails, ForwardAndReverseAreExactMirrors)
{
    auto a = arena::heap(1 << 14);
    (void)a.push<int>(1);
    (void)a.push_array<double>(3);
    (void)a.push_string(std::string_view{ "mirror" });
    (void)a.push<Tracked>(2);
    (void)a.push_array<short>(7);
    (void)a.push<char>('z');

    std::vector<std::byte*> forward_data;
    std::vector<std::size_t> forward_sizes;
    for (auto it = a.iterator(); it.has_next(); it.skip())
    {
        forward_data.push_back(it.peek().data);
        forward_sizes.push_back(it.peek().size);
    }

    std::vector<std::byte*> reverse_data;
    std::vector<std::size_t> reverse_sizes;
    for (auto it = a.reverse_iterator(); it.has_next(); it.skip())
    {
        reverse_data.push_back(it.peek().data);
        reverse_sizes.push_back(it.peek().size);
    }

    UNSIGNED_LONGS_EQUAL(6, forward_data.size());
    std::reverse(reverse_data.begin(), reverse_data.end());
    std::reverse(reverse_sizes.begin(), reverse_sizes.end());
    CHECK_TRUE(forward_data == reverse_data);
    CHECK_TRUE(forward_sizes == reverse_sizes);

    // Walking forward, every payload starts after the previous one ends.
    for (std::size_t i = 1; i < forward_data.size(); ++i)
        CHECK_TRUE(forward_data[i] >= forward_data[i - 1] + forward_sizes[i - 1]);

    a.reset();
    Tracked::reset();
}

TEST(IterationDetails, HasNextIsStableUntilTheIteratorMoves)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);

    auto forward = a.iterator();
    auto reverse = a.reverse_iterator();

    CHECK_TRUE(forward.has_next());
    CHECK_TRUE(forward.has_next());
    CHECK_TRUE(reverse.has_next());
    (void)forward.next<int>();
    (void)reverse.next<int>();
    CHECK_FALSE(forward.has_next());
    CHECK_FALSE(forward.has_next());
    CHECK_FALSE(reverse.has_next());
}

TEST(IterationDetails, AMovedFromArenaHasNothingToIterate)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);

    auto b = std::move(a);

    CHECK_FALSE(a.iterator().has_next());
    CHECK_FALSE(a.reverse_iterator().has_next());
    POINTERS_EQUAL(nullptr, a.iterator().peek().data);
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    CHECK_TRUE(a.user_data() == 0);
#ifdef ENGRAM_HAS_RTTI
    CHECK_FALSE(a.iterator<int>().has_next());
    CHECK_FALSE(a.reverse_iterator<int>().has_next());
#endif

    // The pushes moved with the storage.
    auto it = b.iterator();
    LONGS_EQUAL(1, it.next<int>());
    CHECK_FALSE(it.has_next());
}

TEST(IterationDetails, EveryPayloadLiesInsideTheArena)
{
    auto a = arena::heap(1 << 14);
    (void)a.push<int>(1);
    (void)a.push_array<Tracked>(3, 4);
    (void)a.push_string(std::string_view{ "inside" });

    auto bytes = a.data();
    for (auto it = a.iterator(); it.has_next(); it.skip())
    {
        auto info = it.peek();
        CHECK_TRUE(info.data >= bytes.data() + info.header_size);
        CHECK_TRUE(info.data + info.size <= bytes.data() + a.used());
        CHECK_TRUE(a.contains(info.data));
    }

    a.reset();
    Tracked::reset();
}

TEST(IterationDetails, IteratorsWorkOnAnAdoptedBufferThatIsNotAligned)
{
    std::vector<unsigned char> storage((1 << 14) + 64);
    auto a = arena::adopt(storage.data() + 1, 1 << 14);   // base is nudged up to the max alignment

    (void)a.push<int>(1);
    (void)a.push_array<double>(2);
    (void)a.push<int>(3);

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    UNSIGNED_LONGS_EQUAL(2, it.next_array<double>().size());
    LONGS_EQUAL(3, it.next<int>());
    CHECK_FALSE(it.has_next());

    auto reverse = a.reverse_iterator();
    LONGS_EQUAL(3, reverse.next<int>());
    UNSIGNED_LONGS_EQUAL(2, reverse.next_array<double>().size());
    LONGS_EQUAL(1, reverse.next<int>());
    CHECK_FALSE(reverse.has_next());
}

TEST(IterationDetails, IteratorsWorkOnAStackArena)
{
    ENGRAM_STACK_ARENA(a, 4096);

    (void)a.push<int>(1);
    (void)a.push_string(std::string_view{ "stack" });
    (void)a.push<int>(2);

    auto it = a.iterator();
    LONGS_EQUAL(1, it.next<int>());
    UNSIGNED_LONGS_EQUAL(5, it.next_array<char>().size());
    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());
    LONGS_EQUAL(2, a.reverse_iterator().next<int>());
}

TEST(IterationDetails, NestedArenasKeepTheirOwnHeaders)
{
    auto outer = arena::heap(1 << 14);
    (void)outer.push<int>(1);
    auto& inner = outer.push<arena>(memory_source::heap, 4096);
    (void)inner.push<int>(10);
    (void)inner.push<int>(11);
    (void)outer.push<int>(2);

    // The outer arena sees three pushes: the inner arena is one of them, not its contents.
    UNSIGNED_LONGS_EQUAL(3, outer.push_depth());
    UNSIGNED_LONGS_EQUAL(2, inner.push_depth());

    auto it = outer.iterator();
    LONGS_EQUAL(1, it.next<int>());
    auto& found = it.next<arena>();
    CHECK_TRUE(&found == &inner);
    LONGS_EQUAL(2, it.next<int>());
    CHECK_FALSE(it.has_next());

    auto inside = found.iterator();
    LONGS_EQUAL(10, inside.next<int>());
    LONGS_EQUAL(11, inside.next<int>());
    CHECK_FALSE(inside.has_next());

    inner.pop();
    inner.pop();
    outer.pop();   // the int
    outer.pop();   // the arena, through its stored destructor
    outer.pop();   // the first int
    UNSIGNED_LONGS_EQUAL(0, outer.used());
}

#ifdef ENGRAM_HAS_RTTI
TEST(IterationDetails, TypedIteratorsMatchByTypeNotBySize)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<unsigned>(2u);
    (void)a.push<float>(3.5f);
    (void)a.push<int>(4);
    (void)a.push<long long>(5);

    auto ints = a.iterator<int>();
    LONGS_EQUAL(1, ints.next());
    LONGS_EQUAL(4, ints.next());
    CHECK_FALSE(ints.has_next());

    auto unsigneds = a.iterator<unsigned>();
    UNSIGNED_LONGS_EQUAL(2u, unsigneds.next());
    CHECK_FALSE(unsigneds.has_next());

    auto floats = a.iterator<float>();
    DOUBLES_EQUAL(3.5, floats.next(), 0.0001);
    CHECK_FALSE(floats.has_next());

    auto wide = a.reverse_iterator<long long>();
    LONGS_EQUAL(5, (long)wide.next());
    CHECK_FALSE(wide.has_next());
}

TEST(IterationDetails, TypedIteratorsSeparateSameNamedTypesInDifferentNamespaces)
{
    auto a = arena::heap(4096);
    (void)a.push<alpha::Item>(alpha::Item{ 1 });
    (void)a.push<beta::Item>(beta::Item{ 2 });
    (void)a.push<alpha::Item>(alpha::Item{ 3 });

    auto alphas = a.iterator<alpha::Item>();
    LONGS_EQUAL(1, alphas.next().v);
    LONGS_EQUAL(3, alphas.next().v);
    CHECK_FALSE(alphas.has_next());

    auto betas = a.iterator<beta::Item>();
    LONGS_EQUAL(2, betas.next().v);
    CHECK_FALSE(betas.has_next());
}

TEST(IterationDetails, TypedIteratorsTreatABaseAndItsDerivedTypeAsDifferent)
{
    auto a = arena::heap(4096);
    (void)a.push<Base>(Base{ 1 });
    (void)a.push<Derived>();
    (void)a.push<Base>(Base{ 3 });

    auto bases = a.iterator<Base>();
    LONGS_EQUAL(1, bases.next().v);
    LONGS_EQUAL(3, bases.next().v);
    CHECK_FALSE(bases.has_next());

    CHECK_TRUE(a.iterator<Derived>().has_next());
}

TEST(IterationDetails, TypedIteratorsAcceptConstQualifiedTypes)
{
    auto a = arena::heap(4096);
    (void)a.push<int>(1);
    (void)a.push<double>(2.0);
    (void)a.push<int>(3);

    auto it = a.iterator<const int>();
    const int& first = it.next();
    LONGS_EQUAL(1, first);
    LONGS_EQUAL(3, it.next());
    CHECK_FALSE(it.has_next());
}

TEST(IterationDetails, TypedNextHandsBackTheStoredObject)
{
    auto a = arena::heap(4096);
    auto& pushed = a.push<Tracked>(6);

    auto it = a.iterator<Tracked>();
    auto& visited = it.next();

    CHECK_TRUE(&pushed == &visited);
    visited.value = 60;
    LONGS_EQUAL(60, pushed.value);

    a.pop();
    LONGS_EQUAL(1, Tracked::destroyed);
}

TEST(IterationDetails, TypedAndUntypedIteratorsAgreeOnEveryPayload)
{
    auto a = arena::heap(1 << 14);
    for (int i = 0; i < 12; ++i)
    {
        if (i % 3 == 0)
            (void)a.push<int>(i);
        else if (i % 3 == 1)
            (void)a.push_array<int>(static_cast<std::size_t>(i));
        else
            (void)a.push<double>(i);
    }

    std::vector<std::byte*> untyped_ints;
    for (auto it = a.iterator(); it.has_next(); it.skip())
        if (it.peek().type_name && std::strcmp(it.peek().type_name, typeid(int).name()) == 0)
            untyped_ints.push_back(it.peek().data);

    std::vector<std::byte*> typed_ints;
    for (auto it = a.iterator<int>(); it.has_next(); (void)it.next())
        typed_ints.push_back(it.peek().data);

    UNSIGNED_LONGS_EQUAL(8, typed_ints.size());   // 4 scalars + 4 arrays
    CHECK_TRUE(untyped_ints == typed_ints);
}
#endif // ENGRAM_HAS_RTTI

TEST_GROUP(IterationRegions)
{
    void setup() override { Tracked::reset(); }
};

// A push too big for region 1 lands in a larger later region, leaving region 1 empty:
// the arena's first header is then not at offset 0.
TEST(IterationRegions, ForwardFindsAFirstPushThatLandedInALaterRegion)
{
    auto a = arena::create(memory_source::heap, 256, flags::expand);

    auto big = a.push_array<std::byte>(1000);
    CHECK_FALSE(big.empty());
    CHECK_TRUE(a.capacity() > 256);
    (void)a.push<int>(7);

    auto forward = a.iterator();
    CHECK_TRUE(forward.has_next());
    auto first = forward.next_array<std::byte>();
    UNSIGNED_LONGS_EQUAL(1000, first.size());
    CHECK_TRUE(first.data() == big.data());
    LONGS_EQUAL(7, forward.next<int>());
    CHECK_FALSE(forward.has_next());

    auto reverse = a.reverse_iterator();
    LONGS_EQUAL(7, reverse.next<int>());
    CHECK_TRUE(reverse.next_array<std::byte>().data() == big.data());
    CHECK_FALSE(reverse.has_next());
}

TEST(IterationRegions, ForwardFindsTheFirstPushAfterTheFirstRegionWasEmptied)
{
    auto a = arena::create(memory_source::heap, 256, flags::expand);

    (void)a.push<int>(1);
    a.pop();                                  // region 1 is empty again but still the front
    auto big = a.push_array<std::byte>(1000); // reuses or grows a later region

    auto forward = a.iterator();
    CHECK_TRUE(forward.has_next());
    CHECK_TRUE(forward.next_array<std::byte>().data() == big.data());
    CHECK_FALSE(forward.has_next());
}

TEST(IterationRegions, ForwardSkipsEmptyRegionsBetweenEntries)
{
    auto a = arena::create(memory_source::heap, 256, flags::expand);

    (void)a.push<int>(1);                     // region 1
    (void)a.push_array<std::byte>(1000);      // its own region
    (void)a.push<int>(3);                     // fits the big region's leftover, or a new one

    auto forward = a.iterator();
    LONGS_EQUAL(1, forward.next<int>());
    UNSIGNED_LONGS_EQUAL(1000, forward.next_array<std::byte>().size());
    LONGS_EQUAL(3, forward.next<int>());
    CHECK_FALSE(forward.has_next());

    a.pop();
    a.pop();                                  // leaves a drained region behind the live one
    (void)a.push<int>(4);

    auto again = a.iterator();
    LONGS_EQUAL(1, again.next<int>());
    LONGS_EQUAL(4, again.next<int>());
    CHECK_FALSE(again.has_next());
}

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
TEST(IterationRegions, RestoringPastARegionThatHeldTheFirstPushLeavesNothingToVisit)
{
    auto a = arena::create(memory_source::heap, 256, flags::expand);

    CHECK_TRUE(a.save());
    (void)a.push_array<std::byte>(1000);      // lands in a later region
    CHECK_TRUE(a.restore());

    CHECK_FALSE(a.iterator().has_next());
    CHECK_FALSE(a.reverse_iterator().has_next());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());

    (void)a.push<int>(5);
    auto it = a.iterator();
    LONGS_EQUAL(5, it.next<int>());
    CHECK_FALSE(it.has_next());
}
#endif

// ---------------------------------------------------------------------------
// Iterator correctness against a reference model
//
// A deterministic pseudo-random mix of pushes, untyped pops, user-data tags and
// save/restore pairs is applied to an arena while the same history is kept in a plain
// vector. After every step, the forward, reverse and (with RTTI) typed iterators must
// report exactly that vector: same order, same payload addresses, same sizes / counts /
// flags / user data / type names, and the values stored in the first element.
// ---------------------------------------------------------------------------
namespace {

// Element types the model pushes. `kChar` covers scalars, arrays and strings alike:
// all three are recorded as `char`.
enum Key { kInt, kDouble, kTracked, kWide, kShort, kChar, kKeyCount };

struct Entry
{
    Key key = kInt;
    bool array = false;
    bool string = false;
    std::size_t count = 1;        // elements; characters for a string
    std::byte* data = nullptr;
    std::uint64_t user = 0;
    long first = 0;               // value stored in the first element
};

void set_first(int& v, long x)     { v = static_cast<int>(x); }
void set_first(double& v, long x)  { v = static_cast<double>(x); }
void set_first(short& v, long x)   { v = static_cast<short>(x); }
void set_first(char& v, long x)    { v = static_cast<char>(x); }
void set_first(Tracked& v, long x) { v.value = static_cast<int>(x); }
void set_first(Wide& v, long x)    { v.bytes[0] = static_cast<unsigned char>(x); }

long get_first(const int& v)     { return v; }
long get_first(const double& v)  { return static_cast<long>(v); }
long get_first(const short& v)   { return v; }
long get_first(const char& v)    { return v; }
long get_first(const Tracked& v) { return v.value; }
long get_first(const Wide& v)    { return v.bytes[0]; }

std::size_t element_size(Key key)
{
    switch (key)
    {
    case kInt:     return sizeof(int);
    case kDouble:  return sizeof(double);
    case kTracked: return sizeof(Tracked);
    case kWide:    return sizeof(Wide);
    case kShort:   return sizeof(short);
    default:       return sizeof(char);
    }
}

std::size_t payload_size(const Entry& e)
{
    return e.string ? e.count + 1 : e.count * element_size(e.key);
}

const char* rtti_name(Key key)
{
#ifdef ENGRAM_HAS_RTTI
    switch (key)
    {
    case kInt:     return typeid(int).name();
    case kDouble:  return typeid(double).name();
    case kTracked: return typeid(Tracked).name();
    case kWide:    return typeid(Wide).name();
    case kShort:   return typeid(short).name();
    default:       return typeid(char).name();
    }
#else
    (void)key;
    return nullptr;
#endif
}

long take_first(engram::untyped_iterator& it, Key key)
{
    switch (key)
    {
    case kInt:     return get_first(it.next<int>());
    case kDouble:  return get_first(it.next<double>());
    case kTracked: return get_first(it.next<Tracked>());
    case kWide:    return get_first(it.next<Wide>());
    case kShort:   return get_first(it.next<short>());
    default:       return get_first(it.next<char>());
    }
}

class Model
{
public:
    Model(arena& a, std::uint32_t seed, bool contiguous)
        : m_a(a), m_seed(seed), m_state(seed * 2654435761u + 1u), m_contiguous(contiguous)
    {
        std::snprintf(m_ctx, sizeof(m_ctx), "seed %u, before any step", seed);
    }

    void run(int steps)
    {
        for (int i = 1; i <= steps; ++i)
        {
            std::snprintf(m_ctx, sizeof(m_ctx), "seed %u, step %d", m_seed, i);
            step();
            verify();
        }
        finish();
    }

private:
    std::uint32_t rnd(std::uint32_t n)
    {
        m_state = m_state * 1664525u + 1013904223u;
        return (m_state >> 8) % n;
    }

    // Pops may not go below the newest save point: restore() would then rewind forward.
    std::size_t floor() const { return m_saves.empty() ? 0 : m_saves.back(); }

    void step()
    {
        auto op = rnd(100);
        if (op < 45)
            push_one();
        else if (op < 75)
            pop_one();
        else if (op < 85)
            tag_one();
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
        else if (op < 90)
            save_one();
        else if (op < 95)
            restore_one();
#endif
    }

    template <typename T>
    void push_value(Entry& e, long val)
    {
        if (e.array)
        {
            auto span = m_a.push_array<T>(e.count);
            CHECK_FALSE_TEXT(span.empty(), m_ctx);
            set_first(span[0], val);
            e.data = reinterpret_cast<std::byte*>(span.data());
        }
        else
        {
            auto& ref = m_a.push<T>();
            set_first(ref, val);
            e.data = reinterpret_cast<std::byte*>(&ref);
        }
    }

    void push_one()
    {
        Entry e;
        e.key = static_cast<Key>(rnd(kKeyCount));
        e.array = rnd(3) == 2;
        e.count = e.array ? 1 + rnd(5) : 1;
        auto val = static_cast<long>(1 + rnd(100));
        e.first = val;

        if (e.key == kChar && rnd(3) == 0)
        {
            e.array = e.string = true;
            e.count = rnd(21);
            e.first = e.count ? val : 0;   // an empty string's first character is the terminator
            auto view = m_a.push_string(e.count, static_cast<char>(val));
            CHECK_FALSE_TEXT(view.data() == nullptr, m_ctx);
            e.data = reinterpret_cast<std::byte*>(const_cast<char*>(view.data()));
        }
        else
        {
            switch (e.key)
            {
            case kInt:     push_value<int>(e, val); break;
            case kDouble:  push_value<double>(e, val); break;
            case kTracked: push_value<Tracked>(e, val); break;
            case kWide:    push_value<Wide>(e, val); break;
            case kShort:   push_value<short>(e, val); break;
            default:       push_value<char>(e, val); break;
            }
        }
        m_model.push_back(e);
    }

    void pop_one()
    {
        if (m_model.size() <= floor())
            return;
        m_a.pop();
        m_model.pop_back();
    }

    void tag_one()
    {
        if (m_model.empty())
            return;
        auto high = static_cast<std::uint64_t>(rnd(1u << 30));
        auto low = static_cast<std::uint64_t>(rnd(1u << 30));
        auto tag = (high << 32) | low;
        m_a.set_user_data(tag);
        m_model.back().user = tag;
        CHECK_TRUE_TEXT(m_a.user_data() == tag, m_ctx);
    }

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    void save_one()
    {
        if (m_a.save())
            m_saves.push_back(m_model.size());
    }

    void restore_one()
    {
        if (m_saves.empty())
            return;
        CHECK_TRUE_TEXT(m_a.restore(), m_ctx);
        auto keep = m_saves.back();
        m_saves.pop_back();
        while (m_model.size() > keep)
        {
            // restore() runs no destructors, so these Tracked elements are never destroyed.
            if (m_model.back().key == kTracked)
                m_abandoned += static_cast<long>(m_model.back().count);
            m_model.pop_back();
        }
    }
#endif

    void check_entry(const engram::metadata& info, const Entry& e) const
    {
        POINTERS_EQUAL_TEXT(e.data, info.data, m_ctx);
        CHECK_TRUE_TEXT(info.is_array == e.array, m_ctx);
        CHECK_TRUE_TEXT(info.is_string == e.string, m_ctx);
        UNSIGNED_LONGS_EQUAL_TEXT(e.count, info.count, m_ctx);
        UNSIGNED_LONGS_EQUAL_TEXT(payload_size(e), info.size, m_ctx);
        CHECK_TRUE_TEXT(info.user_data == e.user, m_ctx);
        CHECK_TRUE_TEXT(info.has_destructor == (e.key == kTracked), m_ctx);
        UNSIGNED_LONGS_EQUAL_TEXT(0, info.header_size % kAlign, m_ctx);
        UNSIGNED_LONGS_EQUAL_TEXT(0, reinterpret_cast<std::uintptr_t>(info.data) % kAlign, m_ctx);
        CHECK_TRUE_TEXT(m_a.contains(info.data), m_ctx);

        auto name = rtti_name(e.key);
        if (name)
            STRCMP_EQUAL_TEXT(name, info.type_name, m_ctx);
        else
            POINTERS_EQUAL_TEXT(nullptr, info.type_name, m_ctx);
    }

#ifdef ENGRAM_HAS_RTTI
    template <typename T>
    void verify_typed(Key wanted)
    {
        std::vector<const Entry*> expected;
        for (const auto& e : m_model)
            if (e.key == wanted)
                expected.push_back(&e);

        auto forward = m_a.iterator<T>();
        for (const auto* e : expected)
        {
            CHECK_TRUE_TEXT(forward.has_next(), m_ctx);
            check_entry(forward.peek(), *e);
            LONGS_EQUAL_TEXT(e->first, get_first(forward.next()), m_ctx);
        }
        CHECK_FALSE_TEXT(forward.has_next(), m_ctx);

        auto reverse = m_a.reverse_iterator<T>();
        for (auto it = expected.rbegin(); it != expected.rend(); ++it)
        {
            const auto& e = **it;
            CHECK_TRUE_TEXT(reverse.has_next(), m_ctx);
            check_entry(reverse.peek(), e);
            auto values = reverse.next_array();
            UNSIGNED_LONGS_EQUAL_TEXT(e.array ? e.count : 1, values.size(), m_ctx);
            POINTERS_EQUAL_TEXT(e.data, reinterpret_cast<std::byte*>(values.data()), m_ctx);
            if (!values.empty())
                LONGS_EQUAL_TEXT(e.first, get_first(values[0]), m_ctx);
        }
        CHECK_FALSE_TEXT(reverse.has_next(), m_ctx);
    }
#endif

    void verify()
    {
        UNSIGNED_LONGS_EQUAL_TEXT(m_model.size(), m_a.push_depth(), m_ctx);

        auto forward = m_a.iterator();
        for (const auto& e : m_model)
        {
            CHECK_TRUE_TEXT(forward.has_next(), m_ctx);
            check_entry(forward.peek(), e);
            LONGS_EQUAL_TEXT(e.first, take_first(forward, e.key), m_ctx);
        }
        CHECK_FALSE_TEXT(forward.has_next(), m_ctx);

        auto reverse = m_a.reverse_iterator();
        for (auto it = m_model.rbegin(); it != m_model.rend(); ++it)
        {
            CHECK_TRUE_TEXT(reverse.has_next(), m_ctx);
            check_entry(reverse.peek(), *it);
            LONGS_EQUAL_TEXT(it->first, take_first(reverse, it->key), m_ctx);
        }
        CHECK_FALSE_TEXT(reverse.has_next(), m_ctx);

        if (m_contiguous)
            for (std::size_t i = 1; i < m_model.size(); ++i)
                CHECK_TRUE_TEXT(m_model[i].data >= m_model[i - 1].data + payload_size(m_model[i - 1]), m_ctx);

        if (!m_model.empty())
            CHECK_TRUE_TEXT(m_a.user_data() == m_model.back().user, m_ctx);

#ifdef ENGRAM_HAS_RTTI
        verify_typed<int>(kInt);
        verify_typed<double>(kDouble);
        verify_typed<Tracked>(kTracked);
        verify_typed<Wide>(kWide);
        verify_typed<short>(kShort);
        verify_typed<char>(kChar);
#endif
    }

    // Unwind everything: the arena has to end up empty and every Tracked element that
    // was not abandoned by a restore must have been destroyed by the untyped pops.
    void finish()
    {
        std::snprintf(m_ctx, sizeof(m_ctx), "seed %u, unwinding", m_seed);
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
        while (!m_saves.empty())
            restore_one();
#endif
        while (!m_model.empty())
            pop_one();

        UNSIGNED_LONGS_EQUAL_TEXT(0, m_a.push_depth(), m_ctx);
        UNSIGNED_LONGS_EQUAL_TEXT(0, m_a.used(), m_ctx);
        CHECK_FALSE_TEXT(m_a.iterator().has_next(), m_ctx);
        CHECK_FALSE_TEXT(m_a.reverse_iterator().has_next(), m_ctx);
        LONGS_EQUAL_TEXT(m_abandoned, Tracked::constructed - Tracked::destroyed, m_ctx);
    }

    arena& m_a;
    std::uint32_t m_seed;
    std::uint32_t m_state;
    bool m_contiguous;
    std::vector<Entry> m_model;
    std::vector<std::size_t> m_saves;
    long m_abandoned = 0;
    char m_ctx[64] = {};
};

} // namespace

TEST_GROUP(IteratorModel)
{
    void setup() override { Tracked::reset(); }
};

TEST(IteratorModel, FlatHeapArena)
{
    for (std::uint32_t seed = 1; seed <= 6; ++seed)
    {
        auto a = arena::heap(1 << 20);
        Model(a, seed, true).run(600);
        Tracked::reset();
    }
}

TEST(IteratorModel, GrowableArenaWithSmallRegions)
{
    for (std::size_t region : { std::size_t{ 128 }, std::size_t{ 256 }, std::size_t{ 1024 } })
        for (std::uint32_t seed = 1; seed <= 4; ++seed)
        {
            // Pushes larger than a region take a region of their own, so regions of every
            // size end up linked, drained and reused while the model runs.
            auto a = arena::create(memory_source::heap, region, flags::expand);
            Model(a, seed * 31 + static_cast<std::uint32_t>(region), false).run(500);
            Tracked::reset();
        }
}

TEST(IteratorModel, GrowableArenaWithACustomGrowthPolicy)
{
    for (std::uint32_t seed = 1; seed <= 3; ++seed)
    {
        auto a = arena::heap(192, std::function<std::size_t(std::size_t)>(
            [](std::size_t current) { return current + 64; }));
        Model(a, seed + 100, false).run(500);
        Tracked::reset();
    }
}

TEST(IteratorModel, AdoptedBufferThatIsNotAligned)
{
    for (std::uint32_t seed = 1; seed <= 3; ++seed)
    {
        std::vector<unsigned char> storage((1 << 18) + 64);
        auto a = arena::adopt(storage.data() + 3, 1 << 18);
        Model(a, seed + 200, true).run(500);
        Tracked::reset();
    }
}

TEST(IteratorModel, StackArena)
{
    ENGRAM_STACK_ARENA(a, 48 * 1024);
    Model(a, 300, true).run(150);
}

TEST(IteratorModel, SliceOfAParentArena)
{
    auto parent = arena::heap(1 << 20);
    auto sub = parent.slice(4096, 1 << 18);
    Model(sub, 400, true).run(500);
}

// ---------------------------------------------------------------------------
// Exceptions thrown by constructors
// ---------------------------------------------------------------------------
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
TEST_GROUP(ExceptionSafety)
{
    void setup() override { Fragile::reset(); }
};

#ifdef ENGRAM_MASK_EXCEPTIONS
TEST(ExceptionSafety, ATruncatedArrayKeepsAConsistentHeader)
{
    Fragile::reset(2);
    auto a = arena::heap(4096);

    auto span = a.push_array<Fragile>(5);

    UNSIGNED_LONGS_EQUAL(2, span.size());
    auto info = a.iterator().peek();
    UNSIGNED_LONGS_EQUAL(2, info.count);
    UNSIGNED_LONGS_EQUAL(2 * sizeof(Fragile), info.size);
    UNSIGNED_LONGS_EQUAL(info.header_size + aligned(2 * sizeof(Fragile) + kGuardSz), a.used());
    UNSIGNED_LONGS_EQUAL(1, a.push_depth());

    a.pop_array(span);
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    LONGS_EQUAL(0, Fragile::live);
}

TEST(ExceptionSafety, AnArrayWhoseFirstElementThrowsLeavesNothingBehind)
{
    Fragile::reset(0);
    auto a = arena::heap(4096);

    auto span = a.push_array<Fragile>(3);

    CHECK_TRUE(span.empty());
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    CHECK_FALSE(a.iterator().has_next());
}
#else
TEST(ExceptionSafety, AThrowingPushLeavesNoHeaderBehind)
{
    Fragile::reset(0);
    auto a = arena::heap(4096);

    bool thrown = false;
    try
    {
        (void)a.push<Fragile>(1);
    }
    catch (const Boom&)
    {
        thrown = true;
    }

    CHECK_TRUE(thrown);
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
    CHECK_FALSE(a.iterator().has_next());
}

TEST(ExceptionSafety, AThrowingArrayElementUnwindsTheWholePush)
{
    Fragile::reset(2);
    auto a = arena::heap(4096);

    bool thrown = false;
    try
    {
        (void)a.push_array<Fragile>(5);
    }
    catch (const Boom&)
    {
        thrown = true;
    }

    CHECK_TRUE(thrown);
    LONGS_EQUAL(0, Fragile::live);
    UNSIGNED_LONGS_EQUAL(0, a.used());
    UNSIGNED_LONGS_EQUAL(0, a.push_depth());
}
#endif // ENGRAM_MASK_EXCEPTIONS
#endif // exceptions enabled

#endif // ENGRAM_ENABLE_METADATA

int main(int argc, char** argv)
{
#if defined(_WIN32) && defined(_DEBUG)
    // Print a failed assert() and abort instead of blocking on the debug CRT's dialog.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    return CommandLineTestRunner::RunAllTests(argc, argv);
}
