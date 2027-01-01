#include "Cafe/OS/RPL/rpl_game_faults.h"
#include "Cafe/OS/RPL/rpl_structs.h"
#include "Cafe/HW/Espresso/PPCState.h"

// Havok's animation sampler keeps a small table of functions in a static that is filled the first
// time it is needed. The compiled code marks the table as filled before it copies it from its template:
//
//     lwz   rF, flag       first time here?
//     cmpwi rF, 0
//     bne   filled
//     stw   1 -> flag      <- from here on every other thread takes the table for filled
//     li    r5, 16
//     bla   memcpy         <- and only here it is
//   filled:
//     lwzx  r10, index, table
//     mtctr r10
//     bctrl
//
// A second worker thread that comes by in between reads an empty entry and jumps to address 0.
// Seen in Skylanders SuperChargers while a level loads. The template never changes and holds the
// same 16 bytes, so reading the entry from there is always right and needs no waiting.

namespace
{
	constexpr uint32 LI_R5_16 = 0x38A00010;
	constexpr uint32 BCTRL = 0x4E800421;

	uint32 Opcode(uint32 w) { return w >> 26; }
	uint32 RegD(uint32 w) { return (w >> 21) & 31; }
	uint32 RegA(uint32 w) { return (w >> 16) & 31; }
	uint32 RegB(uint32 w) { return (w >> 11) & 31; }
	uint32 Low(uint32 w) { return w & 0xFFFF; }

	bool IsLoad(uint32 w) { return Opcode(w) == 32; }
	bool IsStore(uint32 w) { return Opcode(w) == 36; }
	bool IsStackLoad(uint32 w, uint32 reg) { return IsLoad(w) && RegD(w) == reg && RegA(w) == 1; }

	// the code is that of the table above around the call at index i, returns the instruction to change or -1
	sint64 FindTableLoad(const uint32be* code, size_t i, uint32& templateSlot)
	{
		constexpr size_t BEFORE = 8;
		sint64 flagStore = -1, source = -1, target = -1, targetMove = -1;
		bool size = false;
		for (size_t j = i - BEFORE; j < i; j++)
		{
			const uint32 w = code[j];
			if (w == LI_R5_16)
				size = true;
			else if (IsStackLoad(w, 4))
				source = j;
			else if (IsStackLoad(w, 3))
				target = j;
			else if (IsStore(w) && RegA(w) != 1)
				flagStore = j;
			else if (Opcode(w) == 31 && (w & 0x7FF) == (444 << 1) && RegA(w) == 3 && RegD(w) == RegB(w))
				targetMove = j; // mr r3, rX
		}
		if (!size || source < 0 || flagStore < 0 || (target < 0) == (targetMove < 0))
			return -1;
		const uint32 store = code[flagStore];
		const uint32 setsOne = (14u << 26) | (RegD(store) << 21) | 1; // li rX, 1
		bool one = false, asks = false, skips = false;
		for (size_t j = i - BEFORE - 4; j < i; j++)
		{
			const uint32 w = code[j];
			one |= w == setsOne;
			asks |= IsLoad(w) && RegA(w) == RegA(store) && Low(w) == Low(store);
			skips |= (w >> 16) == 0x4082 && j + ((w & 0xFFFC) >> 2) == i + 1;
		}
		bool calls = false;
		for (size_t j = i + 1; j < i + 12; j++)
			calls |= code[j] == BCTRL;
		if (!one || !asks || !skips || !calls)
			return -1;
		templateSlot = Low(code[source]);
		if (target >= 0)
		{
			// the table's address is read again after the call
			const uint32 w = code[i + 1];
			if (IsLoad(w) && RegA(w) == 1 && Low(w) == Low(code[target]))
				return i + 1;
			return -1;
		}
		// the table's address is kept in a register over the call
		const uint32 reg = RegD(code[targetMove]);
		for (size_t j = i - BEFORE; j < i; j++)
		{
			if (IsStackLoad(code[j], reg))
				return j;
		}
		return -1;
	}

	// The clock of Skylanders SuperChargers counts in 1/8192 of a second. Each frame it cuts that
	// frame's time, scaled by the game's speed, down to a whole number and drops the rest. In slow
	// motion at a high frame rate there is little but rest: at 244 frames a second and a speed below
	// 0.03 the clock stands still, and whatever waits for it waits too. Here the rest is kept for
	// the next frame. At full speed there is none, so nothing changes.
	constexpr uint32 CLOCK_CODE[] = {
		0xED4B02B2, // fmuls f10, f11, f10    ticks of this frame
		0xD001000C, // stfs f0, 0xC(r1)
		0x8121000C, // lwz r9, 0xC(r1)
		0x819F001C, // lwz r12, 0x1C(r31)     the clock
		0x5529007E, // clrlwi r9, r9, 1
		0xFD80501E, // fctiwz f12, f10        <- replaced
	};

	double s_clockRest = 0.0;

	void hleExport_keepClockRest(PPCInterpreter_t* hCPU)
	{
		const double ticks = hCPU->fpr[10].fpr + s_clockRest;
		const sint32 whole = (ticks > -1.0e9 && ticks < 1.0e9) ? (sint32)ticks : 0;
		s_clockRest = (ticks > -1.0e9 && ticks < 1.0e9) ? ticks - whole : 0.0;
		hCPU->fpr[12].guint = 0xFFF8000000000000ULL | (uint32)whole;
		hCPU->instructionPointer = hCPU->spr.LR;
	}

	uint32 MendClock(uint32be* code, size_t count)
	{
		constexpr size_t LENGTH = std::size(CLOCK_CODE);
		std::vector<size_t> places;
		for (size_t i = 0; i + LENGTH <= count; i++)
		{
			size_t same = 0;
			while (same < LENGTH && (uint32)code[i + same] == CLOCK_CODE[same])
				same++;
			if (same == LENGTH)
				places.emplace_back(i + LENGTH - 1);
		}
		// one for a frame under a millisecond and one for all others, in the same function
		if (places.size() != 2 || places[1] - places[0] > 64)
			return 0;
		s_clockRest = 0.0;
		const uint32 callable = PPCInterpreter_makeCallableExportDepr(hleExport_keepClockRest);
		for (size_t place : places)
			code[place] = (18u << 26) | callable | 3; // bla
		return places.size();
	}
}

void RPLLoader_MendGameFaults(RPLModule* rpl)
{
	if (!rpl->IsRPX())
		return;
	uint32be* code = (uint32be*)rpl->regionMappingBase_text.GetPtr();
	const size_t count = rpl->regionSize_text / 4;
	if (!code || count < 32)
		return;
	uint32 mended = 0;
	for (size_t i = 12; i + 12 < count; i++)
	{
		const uint32 w = code[i];
		if (Opcode(w) != 18 || (w & 1) == 0)
			continue;
		uint32 templateSlot;
		const sint64 at = FindTableLoad(code, i, templateSlot);
		if (at < 0 || Low(code[at]) == templateSlot)
			continue;
		code[at] = (code[at] & 0xFFFF0000) | templateSlot;
		mended++;
	}
	if (mended != 0)
		cemuLog_log(LogType::Force, "Mended {} places in '{}' where a thread could read a table before it was filled", mended, rpl->moduleName);
	if (MendClock(code, count) != 0)
		cemuLog_log(LogType::Force, "Mended the clock in '{}' that lost time in slow motion", rpl->moduleName);
}
