#include "CreatureSpells.h"
#include "Config.h"
#include "CreatureRegistry.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "Notices.h"
#include "SessionOptions.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Ported, with changes, from Scorpio's "10 creature powers", by permission: the attack loops raised from three to ten, the
// times of use kept outside the creature, and the choice in turn or at random. Ours: all ten while possessed (one shift in the
// action's reader), keys that leave the game's own alone, a choice at random that keeps no state, the host's limit, the spells put
// in by what the level's data holds, a hundred in pages of ten, a type's own spells and special abilities changed, and nothing
// changed in the game unless a mod changes a creature's spells.
namespace KeeperForge2 {
	namespace {
		namespace Address = Game::Address;
		namespace Offset = Game::Offset;
		// A creature type's own places for spells in its data, and how many a creature may have with ours.
		constexpr std::size_t OwnPlaces = 3;
		constexpr std::size_t MostSpells = CreatureRegistry::MostPowers;
		constexpr std::size_t EntrySize = 0x13;
		constexpr std::uint32_t NoEntry = 0xFF;
		// While possessing, spells are in pages of ten. The interface keeps the place in the page (3 bits up); the two numbers after a
		// page's last are the spells on the special abilities' keys, whatever the page, then comes Group (3 in the game). For the
		// action's reader Group is the number after the last spell of all.
		constexpr std::uint32_t PageSize = 10;
		constexpr std::uint32_t PageCount = MostSpells / PageSize;
		constexpr std::uint32_t FirstSpecial = PageSize;
		constexpr std::uint32_t SpecialCount = 2;
		constexpr auto GroupNumber = static_cast<std::uint8_t>(FirstSpecial + SpecialCount);
		constexpr auto GroupBits = static_cast<std::uint8_t>(GroupNumber << 3);
		// Where the game keeps them: a creature type's spells, how many and its two special abilities, a creature's times of use, a thing's tag, and the
		// interface's chosen spell (3 bits up; below it 1 melee, 2 and 4 the special abilities).
		constexpr std::uintptr_t TypeSpells = 0x5E1;
		constexpr std::uintptr_t TypeSpellCount = 0x789;
		constexpr std::uintptr_t TypeSpecials = 0x673;
		constexpr std::uintptr_t CreatureSpellTimes = 0x41B;
		constexpr std::uintptr_t ThingTag = 0x4;
		constexpr std::uintptr_t InterfaceChosenSpell = 0x13D9;
		using Entry = std::array<std::uint8_t, EntrySize>;

		template<typename T> T Load(const void* at) {
			T value{};
			std::memcpy(&value, at, sizeof(value));
			return value;
		}
		template<typename Fn> Fn WorldMethod(void* world, std::uintptr_t slot) {
			return *reinterpret_cast<Fn*>(*reinterpret_cast<std::uintptr_t*>(world) + slot);
		}
		std::uint8_t* OwnEntry(std::uint8_t* data, std::size_t place) { return data + TypeSpells + place * EntrySize; }

		// ---- The limit (creature_spell_limit, the host's in multiplayer), in row 7's last free byte of the lobby's creature list.
		constexpr std::uint32_t LimitRow = 7;
		constexpr std::size_t LimitByte = Game::CreatureListFreeByte + 2;
		std::size_t localLimit = MostSpells;
		std::size_t sessionLimit = OwnPlaces;
		std::uint8_t* LimitCell(const std::uint8_t* frontEnd) {
			if (Load<std::uint32_t>(frontEnd + Offset::LobbyCreatureCount) <= LimitRow) return nullptr;
			auto* rows = Load<std::uint8_t*>(frontEnd + Offset::LobbyCreatureList);
			return rows != nullptr ? rows + LimitRow * Game::CreatureListEntrySize + LimitByte : nullptr;
		}
		void WriteLimit(std::uint8_t* frontEnd) {
			if (auto* cell = LimitCell(frontEnd)) *cell = static_cast<std::uint8_t>(localLimit);
		}
		void ReadLimit(const std::uint8_t* frontEnd) {
			// 0: it was not sent; everyone then plays with the game's three.
			const auto* cell = LimitCell(frontEnd);
			sessionLimit = cell != nullptr && *cell >= OwnPlaces && *cell <= MostSpells ? *cell : OwnPlaces;
		}
		std::size_t Limit() { return SessionOptions::UsesSessionValues() ? sessionLimit : localLimit; }

		// ---- The spells of each creature type with some of ours, by its data in the level. The type's own three places are filled
		// first; the rest are here. Kept between levels, as the data may be too: what is in it says whether ours are still there.
		struct Given {
			std::uint8_t type = 0;
			std::size_t limit = 0;
			std::size_t total = 0;
			std::array<Entry, MostSpells> entries{};
			// The type's own ones as the game read them.
			std::vector<Entry> originals;
			// The place of the spell on a special ability's key, when it has one.
			std::array<std::optional<std::uint32_t>, 2> specials;
			// How the AI chooses; nothing: the game's way.
			std::optional<PowerSelection> choice;
		};
		std::unordered_map<const std::uint8_t*, Given> given;
		bool StillThere(std::uint8_t* data, const Given& kept) {
			if (data[TypeSpellCount] != kept.total) return false;
			for (std::size_t i = 0; i < (std::min)(kept.total, OwnPlaces); ++i) {
				if (std::memcmp(OwnEntry(data, i), kept.entries[i].data(), EntrySize) != 0) return false;
			}
			return true;
		}
		const Given* GivenTo(const std::uint8_t* data) {
			const auto found = given.find(data);
			return found != given.end() && data[TypeSpellCount] == found->second.total ? &found->second : nullptr;
		}
		void Give(std::uint8_t type, std::uint8_t* data, std::uint8_t registeredType, const CreatureRegistry::SpellChanges& changes) {
			for (std::size_t i = 0; i < changes.specials.size(); ++i) {
				if (changes.specials[i]) data[TypeSpecials + i] = static_cast<std::uint8_t>(changes.specials[i]->ability);
			}
			const auto limit = Limit();
			const auto found = given.find(data);
			const bool ours = found != given.end() && found->second.type == type && StillThere(data, found->second);
			if (ours && found->second.limit == limit) return;
			Given kept;
			kept.type = type;
			kept.limit = limit;
			kept.choice = changes.choice;
			if (!kept.choice && !changes.powers.empty()) kept.choice = PowerSelection::Rotation;
			if (ours) kept.originals = found->second.originals;
			else {
				const std::size_t count = data[TypeSpellCount];
				kept.originals.resize(count <= OwnPlaces ? count : CreatureRegistry::OwnPowerCount(registeredType));
				for (std::size_t i = 0; i < kept.originals.size(); ++i) std::memcpy(kept.originals[i].data(), OwnEntry(data, i), EntrySize);
				// Some types have places counted with no spell in them.
				std::erase_if(kept.originals, [](const Entry& entry) { return entry[0] == 0; });
			}
			// Cast as the type's last spell of its own is: from where, how late, with which movement. A type with none casts from
			// about a head's height, just in front of it (tiles, 12 bits of fraction).
			Entry model{};
			if (!kept.originals.empty()) model = kept.originals.back();
			else {
				const std::int32_t from[3] = { 0, -0x4CC, 0x666 };
				std::memcpy(model.data() + 6, from, sizeof(from));
			}
			const auto put = [&kept](Entry entry, const CreaturePower& power) {
				entry[0] = power.spellId;
				entry[1] = power.unlockLevel;
				kept.entries[kept.total++] = entry;
			};
			for (std::size_t i = 0; i < OwnPlaces; ++i) {
				const bool has = i < kept.originals.size();
				if (!changes.own[i]) {
					if (has) kept.entries[kept.total++] = kept.originals[i];
				}
				else if (changes.own[i]->spellId != 0) put(has ? kept.originals[i] : model, *changes.own[i]);
			}
			// A special ability's spell comes before the added ones, so a low limit does not leave it out.
			std::array<std::uint8_t, 2> early{};
			for (std::size_t i = 0; i < changes.specials.size(); ++i) {
				if (!changes.specials[i] || changes.specials[i]->spell.spellId == 0) continue;
				auto power = changes.specials[i]->spell;
				for (std::size_t place = 0; place < kept.total && !kept.specials[i]; ++place) {
					if (kept.entries[place][0] == power.spellId) kept.specials[i] = static_cast<std::uint32_t>(place);
				}
				if (kept.specials[i] || kept.total >= limit) continue;
				const auto other = std::ranges::find(changes.powers, power.spellId, &CreaturePower::spellId);
				if (other != changes.powers.end()) power = *other;
				kept.specials[i] = static_cast<std::uint32_t>(kept.total);
				put(model, power);
				early[i] = power.spellId;
				if (!kept.choice) kept.choice = PowerSelection::Rotation;
			}
			for (const auto& power : changes.powers) {
				if (kept.total >= limit) break;
				if (power.spellId != early[0] && power.spellId != early[1]) put(model, power);
			}
			for (std::size_t i = 0; i < OwnPlaces; ++i) std::memcpy(OwnEntry(data, i), kept.entries[i].data(), EntrySize);
			data[TypeSpellCount] = static_cast<std::uint8_t>(kept.total);
			Logger::Debug("Creature spells: type " + std::to_string(type) + " has " + std::to_string(kept.total) + " (" + std::to_string(kept.originals.size()) + " in the game's data).");
			given.insert_or_assign(data, std::move(kept));
		}

		// ---- The spell the AI chose. The creature keeps its number in four bits (creature + 0x529, the top ones), so for one past the
		// 16th the whole number is here. The game goes on writing the low four bits, and one is only taken while they are the same. Not
		// in saved games: there the four bits count until the creature chooses again.
		std::unordered_map<const std::uint8_t*, std::uint32_t> chosen;
		void __cdecl Choose(const std::uint8_t* creature, std::uint32_t place) {
			if (place > 0xF) chosen[creature] = place;
			else chosen.erase(creature);
		}
		std::uint32_t __cdecl Chosen(const std::uint8_t* creature, std::uint32_t lowBits) {
			const auto found = chosen.find(creature);
			return found != chosen.end() && (found->second & 0xF) == lowBits ? found->second : lowBits;
		}

		// ---- When a creature used each spell. The game keeps three times in the creature; other data follows them, so the rest are
		// here, by creature. A creature being set up starts with none, as its memory may have been another's.
		std::unordered_map<const std::uint8_t*, std::array<std::uint32_t, MostSpells - OwnPlaces>> laterTimes;
		std::uint32_t __cdecl LoadTime(const std::uint8_t* creature, std::uint32_t place) {
			if (place < OwnPlaces) return Load<std::uint32_t>(creature + CreatureSpellTimes + place * 4);
			if (place >= MostSpells) return 0;
			const auto found = laterTimes.find(creature);
			return found != laterTimes.end() ? found->second[place - OwnPlaces] : 0;
		}
		void __cdecl StoreTime(std::uint8_t* creature, std::uint32_t place, std::uint32_t time) {
			if (place < OwnPlaces) std::memcpy(creature + CreatureSpellTimes + place * 4, &time, sizeof(time));
			else if (place < MostSpells) laterTimes[creature][place - OwnPlaces] = time;
		}
		void __cdecl StoreChosenTime(std::uint8_t* creature, std::uint32_t place, std::uint32_t time) { StoreTime(creature, Chosen(creature, place), time); }
		void __cdecl ForgetTimes(std::uint8_t* creature) {
			laterTimes.erase(creature);
			chosen.erase(creature);
			StoreTime(creature, 0, 0);
		}

		// ---- Which ready spell the AI takes: the one with the lowest "last used + time to recharge" in the game. For a creature with
		// added spells the recharge is left out, so the one unused the longest goes first. At random: each ready one's number comes
		// from the game's seed, the turn, the creature and the place, so it is the same on every machine and nothing is kept.
		std::uint32_t turnKey = 0;
		std::uint32_t Mix(std::uint32_t value) {
			value = (value ^ (value >> 16)) * 0x85EBCA6Bu;
			value = (value ^ (value >> 13)) * 0xC2B2AE35u;
			return value ^ (value >> 16);
		}
		std::uint32_t __cdecl ChoiceTime(const std::uint8_t* creature, std::uint32_t place) {
			const auto* kept = GivenTo(Load<const std::uint8_t*>(creature + Offset::CreatureData));
			if (kept == nullptr || kept->choice != PowerSelection::Random) return LoadTime(creature, place);
			const std::uint32_t tag = Load<std::uint16_t>(creature + ThingTag);
			return Mix(Mix(turnKey ^ (tag * 0x9E3779B9u)) + place) & 0x3FFFFFFFu;
		}
		using RechargeFn = std::uint32_t(__fastcall*)(void* spell, void* unused, std::uint8_t* creature);
		std::uint32_t __fastcall ChoiceRecharge(void* spell, void* unused, std::uint8_t* creature) {
			const auto* kept = GivenTo(Load<const std::uint8_t*>(creature + Offset::CreatureData));
			if (kept != nullptr && kept->choice) return 0;
			return reinterpret_cast<RechargeFn>(Game::Resolve(Address::SpellRechargeTime))(spell, unused, creature);
		}

		using SpellEntryFn = std::uint8_t*(__fastcall*)(std::uint8_t* data, void* unused, std::uint32_t place);
		SpellEntryFn originalSpellEntry = nullptr;
		std::uint8_t* __fastcall SpellEntryDetour(std::uint8_t* data, void* unused, std::uint32_t place) {
			if (place < OwnPlaces) return originalSpellEntry(data, unused, place);
			if (place < data[TypeSpellCount] && place < MostSpells) {
				const auto found = given.find(data);
				if (found != given.end() && place < found->second.total) return found->second.entries[place].data();
			}
			// The game's empty entry: past the three places the data is something else.
			return originalSpellEntry(data, unused, NoEntry);
		}

		// Each stands in for one instruction: registers and flags are kept, and a load's result goes into the saved copy of its
		// register (after pushad: ebx at + 16, edx at + 20, ecx at + 24, eax at + 28).
#define KF_SPELL_TIME_LOAD(name, function, creature, place, operation, slot) \
		__declspec(naked) void name() { \
			__asm { pushfd } \
			__asm { pushad } \
			__asm { push place } \
			__asm { push creature } \
			__asm { call function } \
			__asm { add esp, 8 } \
			__asm { operation dword ptr [esp + slot], eax } \
			__asm { popad } \
			__asm { popfd } \
			__asm { ret } \
		}
#define KF_SPELL_TIME_STORE(name, function, creature, place) \
		__declspec(naked) void name() { \
			__asm { pushfd } \
			__asm { pushad } \
			__asm { push eax } \
			__asm { push place } \
			__asm { push creature } \
			__asm { call function } \
			__asm { add esp, 12 } \
			__asm { popad } \
			__asm { popfd } \
			__asm { ret } \
		}
		KF_SPELL_TIME_LOAD(BestTimeStub, ChoiceTime, esi, eax, mov, 20)       // mov edx, [esi + eax * 4 + 0x41B]
		KF_SPELL_TIME_LOAD(ReadyTimeStub, LoadTime, esi, edi, mov, 24)        // mov ecx, [esi + edi * 4 + 0x41B]
		KF_SPELL_TIME_LOAD(ReadyAddTimeStub, LoadTime, esi, edi, add, 16)     // add ebx, [esi + edi * 4 + 0x41B]
		KF_SPELL_TIME_LOAD(ProgressTimeStub, LoadTime, ebx, esi, mov, 24)     // mov ecx, [ebx + esi * 4 + 0x41B]
		KF_SPELL_TIME_STORE(StoreChosenEdxEcxStub, StoreChosenTime, edx, ecx) // mov [edx + ecx * 4 + 0x41B], eax, the number from four bits
		KF_SPELL_TIME_STORE(StoreChosenEcxEdxStub, StoreChosenTime, ecx, edx)
		KF_SPELL_TIME_STORE(StoreEdxEcxStub, StoreTime, edx, ecx)             // the same, the whole number
		KF_SPELL_TIME_STORE(StoreEdxEbpStub, StoreTime, edx, ebp)
		KF_SPELL_TIME_STORE(StoreEsiEcxStub, StoreTime, esi, ecx)
#undef KF_SPELL_TIME_LOAD
#undef KF_SPELL_TIME_STORE
		// mov ecx, [eax]; mov eax, [ebp - 0xC]: the AI's loop walks the times with a pointer; the place is at ebp - 0xC.
		__declspec(naked) void CandidateTimeStub() {
			__asm {
				pushfd
				pushad
				push dword ptr [ebp - 0Ch]
				push esi
				call ChoiceTime
				add esp, 8
				mov dword ptr [esp + 24], eax
				mov eax, dword ptr [ebp - 0Ch]
				mov dword ptr [esp + 28], eax
				popad
				popfd
				ret
			}
		}
		// mov [esi + 0x41B], edx (0), as a creature is set up.
		__declspec(naked) void SetUpStub() {
			__asm {
				pushfd
				pushad
				push esi
				call ForgetTimes
				add esp, 4
				popad
				popfd
				ret
			}
		}

		// ---- The AI's chosen spell: written with the creature in esi and the number in al or bl, just before it is shifted up.
		// shl al, 4; or al, cl
		__declspec(naked) void ChosenForTargetStub() {
			__asm {
				pushad
				movzx eax, al
				push eax
				push esi
				call Choose
				add esp, 8
				popad
				shl al, 4
				or al, cl
				ret
			}
		}
		// shl al, 4; or al, 3
		__declspec(naked) void ChosenForAttackStub() {
			__asm {
				pushad
				movzx eax, al
				push eax
				push esi
				call Choose
				add esp, 8
				popad
				shl al, 4
				or al, 3
				ret
			}
		}
		// shl bl, 4; and al, 0xF
		__declspec(naked) void ChosenForHelpStub() {
			__asm {
				pushad
				movzx eax, bl
				push eax
				push esi
				call Choose
				add esp, 8
				popad
				shl bl, 4
				and al, 0Fh
				ret
			}
		}
		// and eax, 0xFF; shr eax, 4 with the creature in esi, before its spell is looked up. ecx is the type's data.
		__declspec(naked) void ChosenEntryStub() {
			__asm {
				push ecx
				push edx
				and eax, 0FFh
				shr eax, 4
				push eax
				push esi
				call Chosen
				add esp, 8
				pop edx
				pop ecx
				ret
			}
		}
		using SpellReadyFn = std::uint32_t(__fastcall*)(std::uint8_t* creature, void* unused, std::uint8_t* data, std::uint32_t place);
		std::uint32_t __fastcall ChosenReady(std::uint8_t* creature, void* unused, std::uint8_t* data, std::uint32_t place) {
			return reinterpret_cast<SpellReadyFn>(Game::Resolve(Address::CreatureSpellReady))(creature, unused, data, Chosen(creature, place & 0xFF));
		}
		using StartStateFn = std::uint32_t(__fastcall*)(std::uint8_t* creature, void* unused, std::uint32_t state, std::uint32_t frames, std::uint32_t place, std::uint32_t target, std::uint32_t flag);
		std::uint32_t __fastcall ChosenCast(std::uint8_t* creature, void* unused, std::uint32_t state, std::uint32_t frames, std::uint32_t place, std::uint32_t target, std::uint32_t flag) {
			return reinterpret_cast<StartStateFn>(Game::Resolve(Address::CreatureStartState))(creature, unused, state, frames, Chosen(creature, place & 0xFF), target, flag);
		}

		// ---- Possession: the page of ten spells the keys, the icons and the attack are of, on this machine only. It goes back to the
		// first once the creature it was turned for is left.
		std::uint32_t shownPage = 0;
		std::uint16_t pagePlayer = 0;
		std::uint16_t pageCreature = 0;
		const std::uint8_t* ThingOf(std::uint16_t tag) { return reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Address::ThingTable))[tag]; }
		std::uint32_t Page() {
			if (shownPage == 0) return 0;
			const auto* player = ThingOf(pagePlayer);
			if (player == nullptr || Load<std::uint16_t>(player + Offset::PlayerPossessed) != pageCreature) shownPage = 0;
			return shownPage;
		}
		void TurnPage(const std::uint8_t* player, std::uint32_t page) {
			shownPage = page;
			pagePlayer = Load<std::uint16_t>(player + ThingTag);
			pageCreature = Load<std::uint16_t>(player + Offset::PlayerPossessed);
		}
		const std::uint8_t* PossessedBy(const std::uint8_t* playerInterface) {
			const auto* player = ThingOf(Load<std::uint16_t>(playerInterface + Offset::InterfacePlayerTag));
			const auto tag = player != nullptr ? Load<std::uint16_t>(player + Offset::PlayerPossessed) : std::uint16_t{ 0 };
			return tag != 0 ? ThingOf(tag) : nullptr;
		}
		bool Usable(const std::uint8_t* creature, std::uint8_t* data, std::uint32_t place) {
			const auto* entry = SpellEntryDetour(data, nullptr, place);
			return entry[0] != 0 && entry[1] <= creature[Offset::CreatureLevel];
		}
		// The places of the spells the possessed creature has learned. The pages are filled from these, so a spell not learned yet takes
		// no place in one. Made again each game turn (UpdateLearned), not at every look, so the chosen spell can be kept when it changes.
		std::vector<std::uint32_t> learned;
		const std::uint8_t* learnedCreature = nullptr;
		const std::uint8_t* learnedData = nullptr;
		std::vector<std::uint32_t> FindLearned(const std::uint8_t* creature, std::uint8_t* data) {
			std::vector<std::uint32_t> places;
			const auto count = (std::min)(static_cast<std::uint32_t>(data[TypeSpellCount]), static_cast<std::uint32_t>(MostSpells));
			for (std::uint32_t place = 0; place < count; ++place) if (Usable(creature, data, place)) places.push_back(place);
			return places;
		}
		const std::vector<std::uint32_t>& Learned(const std::uint8_t* creature, std::uint8_t* data) {
			if (creature != learnedCreature || data != learnedData) {
				learned = FindLearned(creature, data);
				learnedCreature = creature;
				learnedData = data;
			}
			return learned;
		}
		void ForgetLearned() {
			learned.clear();
			learnedCreature = nullptr;
			learnedData = nullptr;
		}
		// How many spells that page shows.
		std::uint32_t CountInPage(const std::vector<std::uint32_t>& places, std::uint32_t page) {
			const auto count = static_cast<std::uint32_t>(places.size());
			const auto start = page * PageSize;
			return count > start ? (std::min)(count - start, PageSize) : 0;
		}
		// A spell learned while possessed moves those after it on by one: the chosen one stays chosen, on the page it is on now.
		void UpdateLearned() {
			auto* playerInterface = reinterpret_cast<std::uint8_t*>(Game::Resolve(Address::PlayerInterface));
			const auto* creature = PossessedBy(playerInterface);
			auto* data = creature != nullptr ? Load<std::uint8_t*>(creature + Offset::CreatureData) : nullptr;
			if (data == nullptr) {
				ForgetLearned();
				return;
			}
			if (creature != learnedCreature || data != learnedData) {
				Learned(creature, data);
				return;
			}
			auto now = FindLearned(creature, data);
			if (now == learned) return;
			auto& choice = playerInterface[InterfaceChosenSpell];
			const std::uint32_t place = choice >> 3;
			const std::uint32_t index = Page() * PageSize + place;
			if ((choice & 1) == 0 && place < PageSize && index < learned.size()) {
				const auto found = std::ranges::find(now, learned[index]);
				const auto to = found != now.end() ? static_cast<std::uint32_t>(found - now.begin()) : 0;
				shownPage = to / PageSize;
				if (shownPage != 0) {
					const auto* player = ThingOf(Load<std::uint16_t>(playerInterface + Offset::InterfacePlayerTag));
					TurnPage(player, shownPage);
				}
				choice = static_cast<std::uint8_t>((choice & 7) | ((to % PageSize) << 3));
			}
			learned = std::move(now);
			if (CountInPage(learned, shownPage) == 0) shownPage = 0;
		}
		// The interface's place, in the page or a special ability's spell, as one of all the creature's.
		std::uint32_t RealPlace(std::uint8_t* data, std::uint32_t place) {
			if (place < PageSize) {
				const auto* creature = PossessedBy(reinterpret_cast<const std::uint8_t*>(Game::Resolve(Address::PlayerInterface)));
				if (creature == nullptr || Load<const std::uint8_t*>(creature + Offset::CreatureData) != data) return NoEntry;
				const auto& places = Learned(creature, data);
				const auto index = Page() * PageSize + place;
				return index < places.size() ? places[index] : NoEntry;
			}
			const auto* kept = place < FirstSpecial + SpecialCount ? GivenTo(data) : nullptr;
			return kept != nullptr ? kept->specials[place - FirstSpecial].value_or(NoEntry) : NoEntry;
		}
		std::uint8_t* __fastcall PageEntry(std::uint8_t* data, void*, std::uint32_t place) {
			return SpellEntryDetour(data, nullptr, RealPlace(data, place & 0xFF));
		}
		std::uint32_t __fastcall PageReady(std::uint8_t* creature, void* unused, std::uint8_t* data, std::uint32_t place) {
			return reinterpret_cast<SpellReadyFn>(Game::Resolve(Address::CreatureSpellReady))(creature, unused, data, RealPlace(data, place & 0xFF));
		}
		std::uint32_t __fastcall PageProgress(std::uint8_t* creature, void* unused, std::uint8_t* data, std::uint32_t place) {
			return reinterpret_cast<SpellReadyFn>(Game::Resolve(Address::CreatureSpellProgress))(creature, unused, data, RealPlace(data, place & 0xFF));
		}

		// The attack's action, which every machine gets: x and an angle, y and an angle, z with an angle, the melee bit and the place in
		// the page (the top four bits). The page goes into four bits its reader leaves out: the first word's top one, the second's, and
		// the third's 25 and 26.
		constexpr std::uint32_t TopBit = 0x80000000u;
		constexpr std::uint32_t MeleeBit = 0x08000000u;
		constexpr std::uint32_t PageHighBits = 0x06000000u;
		// The first word is on the stack, the second in ebx, the third in edi, the interface in ebp: the registers as pushad saved them.
		void __cdecl PutPage(std::uint32_t* registers, std::uint32_t* first) {
			auto& third = registers[0];
			auto& second = registers[4];
			std::uint32_t page = 0;
			const auto place = third >> 28;
			if ((third & MeleeBit) == 0 && place < GroupNumber) {
				const auto* creature = PossessedBy(reinterpret_cast<const std::uint8_t*>(registers[2]));
				auto* data = creature != nullptr ? Load<std::uint8_t*>(creature + Offset::CreatureData) : nullptr;
				const auto real = data != nullptr ? RealPlace(data, place) : NoEntry;
				if (real < MostSpells) {
					page = real / PageSize;
					third = (third & 0x0FFFFFFFu) | ((real % PageSize) << 28);
				}
			}
			*first = (*first & ~TopBit) | ((page & 1) != 0 ? TopBit : 0);
			second = (second & ~TopBit) | ((page & 2) != 0 ? TopBit : 0);
			third = (third & ~PageHighBits) | ((page >> 2) << 25);
		}
		// mov edx, [esp + 0x18] (the first word); mov ax, [ebp + 8]
		__declspec(naked) void ActionWordsStub() {
			__asm {
				pushad
				mov eax, esp
				lea ecx, [esp + 3Ch]
				push ecx
				push eax
				call PutPage
				add esp, 8
				popad
				mov edx, dword ptr [esp + 1Ch]
				mov ax, word ptr [ebp + 8]
				ret
			}
		}
		std::uint32_t __cdecl SpellOfAction(const std::uint32_t* action) {
			const auto place = action[2] >> 28;
			if (place >= PageSize) return MostSpells;
			const auto page = (action[0] >> 31) | ((action[1] >> 31) << 1) | (((action[2] & PageHighBits) >> 25) << 2);
			return (page < PageCount ? page * PageSize : 0) + place;
		}
		// sar eax, 0x1C; test edi, 0x8000000 (the melee bit, for the jump after it). The action is at ebp + 8. The game's signed shift
		// made places from 8 up negative.
		__declspec(naked) void ActionSpellStub() {
			__asm {
				push ecx
				push edx
				push dword ptr [ebp + 8]
				call SpellOfAction
				add esp, 4
				pop edx
				pop ecx
				test edi, 8000000h
				ret
			}
		}

		// The game's keys choose melee (1), the first three spells of the page (2 to 4), the special abilities (5, 6) and Group (7).
		// Ours go by the icons shown, the slots: 1 to 4 the first four, Shift with 1 to 7 the fifth to the eleventh. Melee is the first
		// slot of the first page, then come the page's learned spells. Ctrl with 1 to 0 turns to a page.
		constexpr std::uint32_t KeyOne = 0x02;
		constexpr std::uint32_t ShiftOnly = 1;
		constexpr std::uint32_t CtrlOnly = 2;
		// The game's actions on keys 1 to 4: melee and the first three spells.
		constexpr std::uint32_t FirstSpellAction = 6;
		constexpr std::uint32_t DirectKeys = 4;
		constexpr std::uint32_t MostSlots = PageSize + 1;
		constexpr std::uint32_t FirstSpecialAction = 10;
		constexpr std::uint8_t MeleeChosen = 0x01;
		constexpr std::uint8_t SpecialsChosen = 0x06;
		std::uintptr_t keyHandled = 0;
		using ChooseSpellFn = void(__fastcall*)(std::uint8_t* playerInterface, void* unused, std::uint32_t place);
		using KeyMatchesFn = std::uint32_t(__fastcall*)(std::uint8_t* playerInterface, void* unused, std::uint32_t key, std::uint32_t action, std::uint32_t modifiers, std::uint32_t ignoreModifiers);
		void ChooseInPage(std::uint8_t* playerInterface, std::uint32_t place) {
			reinterpret_cast<ChooseSpellFn>(Game::Resolve(Address::InterfaceChooseSpell))(playerInterface, nullptr, place);
			// No special ability chosen, as the game does after its own keys.
			playerInterface[InterfaceChosenSpell] &= static_cast<std::uint8_t>(~SpecialsChosen);
		}
		void ChooseMelee(std::uint8_t* playerInterface) {
			// As the game's own melee key does.
			auto& choice = playerInterface[InterfaceChosenSpell];
			choice = static_cast<std::uint8_t>((choice & ~SpecialsChosen) | MeleeChosen);
		}
		// The icon at that place in the row, from 0; false when there is none.
		bool ChooseSlot(std::uint8_t* playerInterface, const std::uint8_t* creature, std::uint8_t* data, std::uint32_t slot) {
			const auto page = Page();
			if (page == 0) {
				if (slot == 0) {
					ChooseMelee(playerInterface);
					return true;
				}
				--slot;
			}
			if (slot >= CountInPage(Learned(creature, data), page)) return false;
			ChooseInPage(playerInterface, slot);
			return true;
		}
		std::uint32_t TurnToPage(std::uint8_t* playerInterface, const std::uint8_t* player, const std::uint8_t* creature, std::uint8_t* data, std::uint32_t page) {
			// With one page the keys stay the game's.
			if (data[TypeSpellCount] <= PageSize) return 0;
			const auto& places = Learned(creature, data);
			const auto pages = (std::max)((static_cast<std::uint32_t>(places.size()) + PageSize - 1) / PageSize, 1u);
			if (page >= pages) {
				Notices::ShowHint(L"Spells", pages == 1 ? "there is 1 page" : "there are " + std::to_string(pages) + " pages");
				return 1;
			}
			const auto count = CountInPage(places, page);
			const std::string name = "page " + std::to_string(page + 1) + " of " + std::to_string(pages);
			TurnPage(player, page);
			Notices::ShowHint(L"Spells", name);
			auto& choice = playerInterface[InterfaceChosenSpell];
			const bool melee = (choice & MeleeChosen) != 0;
			if (page == 0 && (melee || count == 0)) {
				ChooseMelee(playerInterface);
				return 1;
			}
			// The same place there, or the first. A special ability's spell stays chosen; melee, which is on the first
			// page only, does not.
			const std::uint32_t place = choice >> 3;
			const bool stays = !melee && (place < PageSize ? place < count : place < GroupNumber && Usable(creature, data, RealPlace(data, place)));
			const auto to = stays ? place : 0;
			choice = static_cast<std::uint8_t>(to << 3);
			return 1;
		}
		std::uint32_t __cdecl ChosenByKey(std::uint8_t* playerInterface, std::uint32_t key, std::uint32_t modifiers, const std::uint8_t* player) {
			const auto* creature = ThingOf(Load<std::uint16_t>(player + Offset::PlayerPossessed));
			auto* data = creature != nullptr ? Load<std::uint8_t*>(creature + Offset::CreatureData) : nullptr;
			if (data == nullptr) return 0;
			if (modifiers == CtrlOnly && key >= KeyOne && key < KeyOne + PageCount) return TurnToPage(playerInterface, player, creature, data, key - KeyOne);
			const auto keyMatches = reinterpret_cast<KeyMatchesFn>(Game::Resolve(Address::ActionKeyMatches));
			if (modifiers == ShiftOnly && key >= KeyOne && key < KeyOne + (MostSlots - DirectKeys)) {
				return ChooseSlot(playerInterface, creature, data, DirectKeys + (key - KeyOne)) ? 1 : 0;
			}
			for (std::uint32_t slot = 0; slot < DirectKeys; ++slot) {
				if (keyMatches(playerInterface, nullptr, key, FirstSpellAction + slot, modifiers, 0) == 0) continue;
				// A slot with nothing in it does nothing.
				ChooseSlot(playerInterface, creature, data, slot);
				return 1;
			}
			// A special ability that is a spell: its key chooses it, and the page stays.
			const auto* kept = GivenTo(data);
			if (kept == nullptr) return 0;
			for (std::uint32_t i = 0; i < kept->specials.size(); ++i) {
				if (!kept->specials[i]) continue;
				if (keyMatches(playerInterface, nullptr, key, FirstSpecialAction + i, modifiers, 0) == 0) continue;
				if (Usable(creature, data, *kept->specials[i])) ChooseInPage(playerInterface, FirstSpecial + i);
				return 1;
			}
			return 0;
		}
		// mov edx, [esp + 0x64]; push ebx, before the game compares the pressed key (edi) with its actions, melee's first. The
		// key's modifiers are at esp + 0x64 there and the player at + 0x68.
		__declspec(naked) void PossessionKeyStub() {
			__asm {
				pushfd
				pushad
				push dword ptr [esp + 90h]
				push dword ptr [esp + 90h]
				push edi
				push esi
				call ChosenByKey
				add esp, 16
				test eax, eax
				jz notOurs
				popad
				popfd
				add esp, 4
				jmp dword ptr [keyHandled]
			notOurs:
				popad
				popfd
				push dword ptr [esp]
				mov dword ptr [esp + 4], ebx
				mov edx, dword ptr [esp + 6Ch]
				ret
			}
		}
		// Melee's icon is on the first page only; on the others the spells start in its place.
		std::uintptr_t meleeIconEnd = 0;
		std::uint32_t __cdecl MeleeShown() { return Page() == 0 ? 1 : 0; }
		// mov [esp + 0xD0], ebx, the last of what the icons after it need too. The flags are for the jump after it (melee chosen). Where
		// the melee icon ends, eax is where the next one goes.
		__declspec(naked) void MeleeIconStub() {
			__asm {
				mov dword ptr [esp + 0D4h], ebx
				pushfd
				push eax
				push ecx
				push edx
				call MeleeShown
				test eax, eax
				pop edx
				pop ecx
				pop eax
				jz hidden
				popfd
				ret
			hidden:
				popfd
				add esp, 4
				mov eax, dword ptr [esp + 14h]
				jmp dword ptr [meleeIconEnd]
			}
		}
		// The next icon to draw: those of the page, then the special abilities' spells where the game draws the abilities (which such a
		// creature has none of): at the right edge, one above the other. NoEntry: no more. `frame` is the drawing function's stack: where
		// the next icon goes (x + 0x14, y + 0x18), an icon's size (+ 0x2C), and for the abilities x + 0x1C
		// less + 0x28, y + 0x4C. The creature is at + 0x38, its type's data at + 0x44.
		std::uint32_t __cdecl NextIcon(std::int32_t* frame, std::uint32_t next) {
			auto* data = reinterpret_cast<std::uint8_t*>(frame[0x44 / 4]);
			const auto* creature = reinterpret_cast<const std::uint8_t*>(frame[0x38 / 4]);
			if (next < CountInPage(Learned(creature, data), Page())) return next;
			const auto* kept = GivenTo(data);
			if (kept == nullptr) return NoEntry;
			for (auto place = (std::max)(next, FirstSpecial); place < FirstSpecial + SpecialCount; ++place) {
				const auto index = place - FirstSpecial;
				if (!kept->specials[index]) continue;
				frame[0x14 / 4] = frame[0x1C / 4] - frame[0x28 / 4];
				frame[0x18 / 4] = frame[0x4C / 4] + static_cast<std::int32_t>(index) * frame[0x2C / 4];
				return place;
			}
			return NoEntry;
		}
		// cmp ebp, 3; mov [esp + 0x14], edx, the end of the loop that draws the spells' icons. The comparison's flags are what the jump
		// after it reads, and ebp is the next one.
		__declspec(naked) void IconsStub() {
			__asm {
				mov dword ptr [esp + 18h], edx
				push eax
				push ecx
				push edx
				lea eax, [esp + 10h]
				push ebp
				push eax
				call NextIcon
				add esp, 8
				mov ebp, eax
				cmp ebp, 0FFh
				pop edx
				pop ecx
				pop eax
				ret
			}
		}

		struct CallSite {
			std::uintptr_t address;
			std::vector<std::uint8_t> expected;
			void (*stub)();
		};
		// A call that goes to ours instead.
		struct RedirectedCall {
			std::uintptr_t address;
			std::vector<std::uint8_t> expected;
			const void* to;
		};
		// One changed byte in an instruction.
		struct ByteSite {
			std::uintptr_t address;
			std::vector<std::uint8_t> expected;
			std::size_t at;
			std::uint8_t value;
		};

		// `most`: the most spells any creature type has, where the game's loops end.
		bool ChangeGame(std::uint8_t most) {
			// [all verified in the assembly]
			const CallSite calls[] = {
				{ Address::SpellChoiceBestTime, { 0x8B, 0x94, 0x86, 0x1B, 0x04, 0x00, 0x00 }, &BestTimeStub },
				{ Address::SpellChoiceCandidateTime, { 0x8B, 0x08, 0x8B, 0x45, 0xF4 }, &CandidateTimeStub },
				{ Address::SpellTimeStores[0], { 0x89, 0x84, 0x8A, 0x1B, 0x04, 0x00, 0x00 }, &StoreChosenEdxEcxStub },
				{ Address::SpellTimeStores[1], { 0x89, 0x84, 0x91, 0x1B, 0x04, 0x00, 0x00 }, &StoreChosenEcxEdxStub },
				{ Address::SpellTimeStores[2], { 0x89, 0x84, 0xAA, 0x1B, 0x04, 0x00, 0x00 }, &StoreEdxEbpStub },
				{ Address::SpellTimeStores[3], { 0x89, 0x84, 0x8A, 0x1B, 0x04, 0x00, 0x00 }, &StoreEdxEcxStub },
				{ Address::SpellTimeStores[4], { 0x89, 0x84, 0x8A, 0x1B, 0x04, 0x00, 0x00 }, &StoreEdxEcxStub },
				{ Address::SpellTimeStores[5], { 0x89, 0x84, 0x8E, 0x1B, 0x04, 0x00, 0x00 }, &StoreEsiEcxStub },
				{ Address::SpellTimeSetUp, { 0x89, 0x96, 0x1B, 0x04, 0x00, 0x00 }, &SetUpStub },
				{ Address::SpellReadyTime, { 0x8B, 0x8C, 0xBE, 0x1B, 0x04, 0x00, 0x00 }, &ReadyTimeStub },
				{ Address::SpellReadyAddTime, { 0x03, 0x9C, 0xBE, 0x1B, 0x04, 0x00, 0x00 }, &ReadyAddTimeStub },
				{ Address::SpellProgressTime, { 0x8B, 0x8C, 0xB3, 0x1B, 0x04, 0x00, 0x00 }, &ProgressTimeStub },
				{ Address::PossessionKeys, { 0x8B, 0x54, 0x24, 0x64, 0x53 }, &PossessionKeyStub },
				{ Address::PossessionMeleeIcon, { 0x89, 0x9C, 0x24, 0xD0, 0x00, 0x00, 0x00 }, &MeleeIconStub },
				{ Address::PossessionIcons, { 0x83, 0xFD, 0x03, 0x89, 0x54, 0x24, 0x14 }, &IconsStub },
				{ Address::ChosenSpellWrites[0], { 0xC0, 0xE0, 0x04, 0x0A, 0xC1 }, &ChosenForTargetStub },
				{ Address::ChosenSpellWrites[1], { 0xC0, 0xE0, 0x04, 0x0C, 0x03 }, &ChosenForAttackStub },
				{ Address::ChosenSpellWrites[2], { 0xC0, 0xE3, 0x04, 0x24, 0x0F }, &ChosenForHelpStub },
				{ Address::ChosenSpellEntry, { 0x25, 0xFF, 0x00, 0x00, 0x00, 0xC1, 0xE8, 0x04 }, &ChosenEntryStub },
				{ Address::PossessedActionWords, { 0x8B, 0x54, 0x24, 0x18, 0x66, 0x8B, 0x45, 0x08 }, &ActionWordsStub },
				{ Address::PossessedActionSpell, { 0xC1, 0xF8, 0x1C, 0xF7, 0xC7, 0x00, 0x00, 0x00, 0x08 }, &ActionSpellStub },
			};
			const RedirectedCall redirected[] = {
				{ Address::SpellChoiceRecharges[0], { 0xE8, 0xCB, 0xAC, 0x09, 0x00 }, reinterpret_cast<const void*>(&ChoiceRecharge) },
				{ Address::SpellChoiceRecharges[1], { 0xE8, 0x90, 0xAC, 0x09, 0x00 }, reinterpret_cast<const void*>(&ChoiceRecharge) },
				{ Address::ChosenSpellReady[0], { 0xE8, 0x8B, 0xCC, 0x02, 0x00 }, reinterpret_cast<const void*>(&ChosenReady) },
				{ Address::ChosenSpellReady[1], { 0xE8, 0xDF, 0xC7, 0x02, 0x00 }, reinterpret_cast<const void*>(&ChosenReady) },
				{ Address::ChosenSpellCast[0], { 0xE8, 0x35, 0x6E, 0x03, 0x00 }, reinterpret_cast<const void*>(&ChosenCast) },
				{ Address::ChosenSpellCast[1], { 0xE8, 0x89, 0x69, 0x03, 0x00 }, reinterpret_cast<const void*>(&ChosenCast) },
				{ Address::PossessionSpellEntries[0], { 0xE8, 0xA3, 0x85, 0x08, 0x00 }, reinterpret_cast<const void*>(&PageEntry) },
				{ Address::PossessionSpellEntries[1], { 0xE8, 0xAE, 0x49, 0x08, 0x00 }, reinterpret_cast<const void*>(&PageEntry) },
				{ Address::PossessionSpellEntries[2], { 0xE8, 0x97, 0x49, 0x08, 0x00 }, reinterpret_cast<const void*>(&PageEntry) },
				{ Address::PossessionSpellEntries[3], { 0xE8, 0xC2, 0x2D, 0x07, 0x00 }, reinterpret_cast<const void*>(&PageEntry) },
				{ Address::PossessionSpellEntries[4], { 0xE8, 0xA5, 0x2D, 0x07, 0x00 }, reinterpret_cast<const void*>(&PageEntry) },
				{ Address::PossessionSpellProgress, { 0xE8, 0x32, 0xB2, 0x06, 0x00 }, reinterpret_cast<const void*>(&PageProgress) },
				{ Address::PossessionSpellReady, { 0xE8, 0x03, 0xC3, 0x07, 0x00 }, reinterpret_cast<const void*>(&PageReady) },
			};
			const ByteSite bytes[] = {
				// The loops over a creature's spells.
				{ Address::SpellLoops[0], { 0x83, 0xFB, 0x03 }, 2, most },
				{ Address::SpellLoops[1], { 0x3C, 0x03 }, 1, most },
				{ Address::SpellLoops[2], { 0x3C, 0x03 }, 1, most },
				{ Address::SpellLoops[3], { 0x3C, 0x03 }, 1, most },
				{ Address::PossessionFirstSpell, { 0x83, 0xFF, 0x03 }, 2, most },
				// Group's number.
				{ Address::PossessionGroupKey, { 0x6A, 0x03 }, 1, GroupNumber },
				{ Address::PossessionGroupChosen, { 0x80, 0xFB, 0x03 }, 2, GroupNumber },
				{ Address::PossessionGroupKept, { 0x80, 0xCA, 0x18 }, 2, GroupBits },
				{ Address::PossessionGroupAim, { 0x80, 0xF9, 0x18 }, 2, GroupBits },
				{ Address::PossessionGroupAttack, { 0x3C, 0x18 }, 1, GroupBits },
				{ Address::PossessionGroupIcon, { 0x3C, 0x18 }, 1, GroupBits },
				{ Address::PossessedActionGroup, { 0x83, 0xFF, 0x03 }, 2, static_cast<std::uint8_t>(MostSpells) },
			};
			const auto entry = Game::Resolve(Address::CreatureSpellEntry);
			// Everything is checked before anything is changed: raised loops without the times moved would write over a creature.
			for (const auto& site : calls) if (!Memory::Matches(Game::Resolve(site.address), site.expected)) return false;
			for (const auto& site : bytes) if (!Memory::Matches(Game::Resolve(site.address), site.expected)) return false;
			for (const auto& site : redirected) if (!Memory::Matches(Game::Resolve(site.address), site.expected)) return false;
			// push esi; mov esi, ecx; mov cl, [flag]
			if (!Memory::Matches(entry, { 0x56, 0x8B, 0xF1, 0x8A, 0x0D }) || !Memory::Matches(entry + 9, { 0xB0, 0x01, 0x84, 0xC8 })) return false;
			if (!HookManager::CreateHook(entry, reinterpret_cast<void*>(&SpellEntryDetour), reinterpret_cast<void**>(&originalSpellEntry)) || !HookManager::EnableHook(entry)) {
				HookManager::RemoveHook(entry);
				return false;
			}
			keyHandled = Game::Resolve(Address::PossessionKeyHandled);
			meleeIconEnd = Game::Resolve(Address::PossessionMeleeIconEnd);
			bool written = true;
			for (const auto& site : calls) {
				const auto at = Game::Resolve(site.address);
				written = Memory::WriteCall(at, reinterpret_cast<const void*>(site.stub)) && written;
				if (site.expected.size() > 5) Memory::Fill(at + 5, 0x90, site.expected.size() - 5);
			}
			for (const auto& site : redirected) written = Memory::WriteCall(Game::Resolve(site.address), site.to) && written;
			if (!written) return false;
			for (const auto& site : bytes) Memory::Patch(Game::Resolve(site.address) + site.at, { site.value });
			return true;
		}
		bool ready = false;
		void OnLevelStart() {
			laterTimes.clear();
			chosen.clear();
			shownPage = 0;
			ForgetLearned();
		}
	}

	void CreatureSpells::Install() {
		const auto& types = CreatureRegistry::TypesWithSpellChanges();
		if (types.empty()) return;
		const std::string setting = Config::GetString("creature_spell_limit", "100");
		std::size_t value = 0;
		const auto [end, error] = std::from_chars(setting.data(), setting.data() + setting.size(), value);
		if (error != std::errc{} || end != setting.data() + setting.size() || value < OwnPlaces || value > MostSpells) {
			Logger::Warning("Creature spells: creature_spell_limit \"" + setting + "\" is not a whole number from 3 to 100; using 100.");
			value = MostSpells;
		}
		localLimit = value;
		std::size_t most = OwnPlaces;
		for (const auto& [type, changes] : types) most = (std::max)(most, OwnPlaces + changes.specials.size() + changes.powers.size());
		ready = ChangeGame(static_cast<std::uint8_t>((std::min)(most, MostSpells)));
		if (!ready) {
			Logger::Warning("Creature spells: unexpected game code; what mods change of creatures' spells is left out.");
			return;
		}
		SessionOptions::OnLobbyWrite(&WriteLimit);
		SessionOptions::OnLobbyRead(&ReadLimit);
		SessionOptions::OnLevelStart(&OnLevelStart);
		Logger::Info("Creature spells: mods change those of " + std::to_string(types.size()) + " creature type(s); up to " + std::to_string(localLimit)
			+ " each (the host's limit in multiplayer).");
	}

	void CreatureSpells::BeforeGameTurn() {
		if (!ready) return;
		auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Address::WorldPointer));
		if (world == nullptr) return;
		using TurnFn = std::uint32_t(__fastcall*)(void* world);
		using CountFn = std::uint32_t(__fastcall*)(void* world, void* unused);
		using TypeAtFn = std::uint8_t(__fastcall*)(void* world, void* unused, std::uint32_t index);
		using DataFn = std::uint8_t*(__fastcall*)(void* world, void* unused, std::uint32_t type);
		const auto turn = reinterpret_cast<TurnFn>(Game::Resolve(Address::WorldGameTurn))(world);
		// Back to the first page once the creature is left, even if nothing asks before the next possession.
		Page();
		turnKey = Load<std::uint32_t>(world + Offset::WorldGameSeed) ^ (turn * 0x9E3779B9u);
		// Every turn, as a new level, a loaded game and the level editor's test all read the data again.
		const auto count = WorldMethod<CountFn>(world, Offset::WorldCreatureTypeCount)(world, nullptr);
		for (std::uint32_t index = 0; index < count; ++index) {
			const auto type = WorldMethod<TypeAtFn>(world, Offset::WorldCreatureTypeAt)(world, nullptr, index);
			for (const auto& [registered, changes] : CreatureRegistry::TypesWithSpellChanges()) {
				if (CreatureRegistry::LevelType(registered) != type) continue;
				if (auto* data = WorldMethod<DataFn>(world, Offset::WorldCreatureData)(world, nullptr, type)) Give(type, data, registered, changes);
			}
		}
		UpdateLearned();
	}
}
