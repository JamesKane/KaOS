// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Registers (LLD-05.2 §4.2): described as types, so that a field of another register, an offset
// outside the window and a load of what cannot be read do not compile.
//
//   struct Clock : Reg<0x2C, uint16_t> { using Divider = Field<8, 8>; };
//   regs.update<Clock>([](auto& v) { v.template set<Clock::Divider>(4); });
#pragma once

#include <kaos/driver/platform.hpp>
#include <type_traits>

namespace kaos::driver {

enum class Access : uint8_t { ReadWrite, WriteOnly, ReadClears };

template <uint32_t Offset, class W, Access A = Access::ReadWrite, uint32_t Stride = 0,
          uint32_t Count = 1>
struct Reg {
	static_assert(std::is_unsigned_v<W> && Offset % sizeof(W) == 0 && Stride % sizeof(W) == 0);
	using Word = W;
	using Self = Reg;
	static constexpr uint32_t kOffset = Offset, kStride = Stride, kCount = Count;
	static constexpr Access kAccess = A;

	template <uint32_t First, uint32_t Width, class T = W> struct Field {
		static_assert(Width != 0 && First + Width <= sizeof(W) * 8);
		using Of = Reg;
		using Type = T;
		static constexpr uint32_t kFirst = First;
		static constexpr W kMax = W(~W{0}) >> (sizeof(W) * 8 - Width);
		static constexpr W kMask = W(kMax << First);
	};
	template <uint32_t N> using Bit = Field<N, 1, bool>;
};
template <uint32_t Offset, uint32_t Stride, uint32_t Count, class W, Access A = Access::ReadWrite>
using RegArray = Reg<Offset, W, A, Stride, Count>;
template <uint32_t Offset, class W> using WriteOnly = Reg<Offset, W, Access::WriteOnly>;
template <uint32_t Offset, class W> using ReadClears = Reg<Offset, W, Access::ReadClears>;

template <class F, class R>
concept FieldOf = std::is_same_v<typename F::Of, typename R::Self>;

// What a register holds, or is to hold.
template <class R> struct Value {
	using Word = typename R::Word;
	Word word = 0;

	template <FieldOf<R> F> constexpr typename F::Type get() const
	{
		return static_cast<typename F::Type>((uint64_t{word} & uint64_t{F::kMask}) >> F::kFirst);
	}
	template <FieldOf<R> F>
	constexpr Value& set(typename F::Type to)
	    __attribute__((diagnose_if(static_cast<uint64_t>(to) > F::kMax, "it does not fit the field",
		                           "error")))
	{
		wrong(static_cast<uint64_t>(to) > F::kMax);
		word = static_cast<Word>((uint64_t{word} & ~uint64_t{F::kMask}) |
		                         ((static_cast<uint64_t>(to) << F::kFirst) & uint64_t{F::kMask}));
		return *this;
	}
};

// A window of at least `Size` bytes.
template <Platform P, uint32_t Size> class Mmio
{
  public:
	constexpr Mmio() = default;
	explicit constexpr Mmio(uintptr_t at) : at_(at) {}

	// What follows a read, of memory too, comes after it; what was written to memory before a write
	// is there for the device when the register changes.
	template <class R> Value<R> read(uint32_t i = 0) const
	{
		const Value<R> v = read_relaxed<R>(i);
		P::after_register();
		return v;
	}
	template <class R> void write(Value<R> v, uint32_t i = 0) const
	{
		P::before_register();
		write_relaxed<R>(v, i);
	}
	template <class R> void write(typename R::Word word, uint32_t i = 0) const
	{
		write<R>(Value<R>{word}, i);
	}
	template <class R> Value<R> read_relaxed(uint32_t i = 0) const
	{
		static_assert(R::kAccess != Access::WriteOnly, "it cannot be read back");
		return {P::template load<typename R::Word>(place<R>(i))};
	}
	template <class R> void write_relaxed(Value<R> v, uint32_t i = 0) const
	{
		P::template store<typename R::Word>(place<R>(i), v.word);
	}
	// Not atomic: registers that two threads change have a lock in the driver.
	template <class R, class F>
	    requires(R::kAccess == Access::ReadWrite)
	void update(F&& change, uint32_t i = 0) const
	{
		Value<R> v = read<R>(i);
#ifdef KAOS_DRIVER_FLAW_TWO_LOADS
		v = read<R>(i);
#endif
		change(v);
		write<R>(v, i);
	}
	// One whose place the devicetree says, as with `reg-shift`.
	template <class W> W get(uint32_t offset) const
	{
		wrong(offset + sizeof(W) > Size || offset % sizeof(W) != 0);
		const W v = P::template load<W>(at_ + offset);
		P::after_register();
		return v;
	}
	template <class W> void put(uint32_t offset, W v) const
	{
		wrong(offset + sizeof(W) > Size || offset % sizeof(W) != 0);
		P::before_register();
		P::template store<W>(at_ + offset, v);
	}

  private:
	template <class R> uintptr_t place(uint32_t i) const
	{
		static_assert(R::kOffset + R::kStride * (R::kCount - 1) + sizeof(typename R::Word) <= Size,
		              "a register outside the window");
		wrong(i >= R::kCount);
		return at_ + R::kOffset + uintptr_t{R::kStride} * i;
	}
	uintptr_t at_ = 0;
};

} // namespace kaos::driver
