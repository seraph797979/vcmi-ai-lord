/*
 * ExtraOptionsInfo.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

VCMI_LIB_NAMESPACE_BEGIN

/// LLM lord AI take-over mode (see project requirements §2.2).
enum class ELlmLordMode : int
{
	DISABLED  = 0, // total switch off: every bot uses native Nullkiller2 logic
	DETECT    = 1, // mode A: LLM session starts only after the human player is spotted
	IMMEDIATE = 2, // mode B: LLM session starts on day 1, no native phase
};

/// LLM reasoning tier (independent from Nullkiller2's pawn/knight/rook/queen/king
/// difficulty tiers, see project requirements conflict #2).
enum class ELlmReasoningTier : int
{
	NONE   = 3, // no reasoning pass (thinking disabled), default
	WEAK   = 0, // low reasoning effort, no reflection pass
	MEDIUM = 1, // medium/high reasoning effort, one reflection pass
	STRONG = 2, // strongest reasoning effort, higher reflection budget
};

struct DLL_LINKAGE ExtraOptionsInfo
{
	bool cheatsAllowed = true;
	bool unlimitedReplay = false;

	// ---- LLM lord AI options (project local extension) ----------------------
	/// Master switch. When false, ELlmLordMode must be DISABLED and the whole
	/// LLM chain (MCP client, agent sessions) stays inactive.
	bool llmLordEnabled = false;
	/// Sub-mode, only meaningful when llmLordEnabled is true.
	ELlmLordMode llmMode = ELlmLordMode::DISABLED;
	/// Reasoning tier for the lord agent. Default NONE disables the model's
	/// hidden reasoning pass; this selection is fixed for the started game.
	ELlmReasoningTier llmTier = ELlmReasoningTier::NONE;
	/// Cross-game experience memory. Independent from llmLordEnabled and llmMode.
	bool llmLongTermMemory = false;
	/// Max LLM round-trips per bot per turn (requirements §4.1, default 8).
	int llmMaxCallsPerTurn = 2;
	/// Context budget per single LLM call, in tokens (0 = library default).
	int llmContextLimit = 20000;
	/// Reserved ultra-hard mode (requirements ch.8): instantiated only when built
	/// from source; always disabled in UI.
	bool llmCouncilMode = false;
	/// Allow AI factions to form alliances with each other and with the human.
	/// Off forces total hostility. Reserved mode, disabled in UI.
	bool llmAllianceMode = false;
	/// Within an alliance, the allied lords hold a council before issuing orders.
	/// Only meaningful when llmAllianceMode is on. Reserved mode, disabled in UI.
	bool llmLordCouncil = false;
	/// Weekday bit masks for council meetings: bit 0 = Monday ... bit 6 = Sunday.
	/// Default 1 << 6 (Sunday only). UI stays source-build-only by design.
	int llmCouncilModeDays = 1 << 6;
	int llmLordCouncilDays = 1 << 6;

	// ---- Random map generation options (project local extension) -----------
	/// Give every town on the map a level-2 creature dwelling at game start,
	/// regardless of owner (player, AI or neutral).
	bool startingLevel2Dwelling = false;
	/// Omit obelisks from generated random maps (no grail puzzle).
	bool banRandomMapObelisk = false;
	/// Omit cartographer buildings from generated random maps, forcing manual
	/// exploration instead of buying reveal.
	bool banRandomMapCartographer = false;
	/// Omit hill forts from generated random maps.
	bool banRandomMapHillFort = false;

	bool operator == (const ExtraOptionsInfo & other) const;

	template <typename Handler>
	void serialize(Handler &h)
	{
		h & cheatsAllowed;
		h & unlimitedReplay;
		h & llmLordEnabled;
		h & llmMode;
		h & llmTier;
		h & llmLongTermMemory;
		h & llmMaxCallsPerTurn;
		h & llmContextLimit;
		h & llmCouncilMode;
		h & llmAllianceMode;
		h & llmLordCouncil;
		h & llmCouncilModeDays;
		h & llmLordCouncilDays;
		h & startingLevel2Dwelling;
		h & banRandomMapObelisk;
		h & banRandomMapCartographer;
		h & banRandomMapHillFort;
	}
};

VCMI_LIB_NAMESPACE_END
