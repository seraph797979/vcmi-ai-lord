/*
 * ExtraOptionsInfo.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "ExtraOptionsInfo.h"

VCMI_LIB_NAMESPACE_BEGIN

bool ExtraOptionsInfo::operator == (const ExtraOptionsInfo & other) const
{
	return cheatsAllowed == other.cheatsAllowed &&
			unlimitedReplay == other.unlimitedReplay &&
			llmLordEnabled == other.llmLordEnabled &&
			llmMode == other.llmMode &&
			llmTier == other.llmTier &&
			llmLongTermMemory == other.llmLongTermMemory &&
			llmMaxCallsPerTurn == other.llmMaxCallsPerTurn &&
			llmContextLimit == other.llmContextLimit &&
			llmCouncilMode == other.llmCouncilMode &&
			llmAllianceMode == other.llmAllianceMode &&
			llmLordCouncil == other.llmLordCouncil &&
			llmCouncilModeDays == other.llmCouncilModeDays &&
			llmLordCouncilDays == other.llmLordCouncilDays &&
			startingLevel2Dwelling == other.startingLevel2Dwelling &&
			banRandomMapObelisk == other.banRandomMapObelisk &&
			banRandomMapCartographer == other.banRandomMapCartographer &&
			banRandomMapHillFort == other.banRandomMapHillFort;
}

VCMI_LIB_NAMESPACE_END
