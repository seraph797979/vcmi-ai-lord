/*
 * SaveLocalState.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "NetPacksBase.h"

#include "../json/JsonNode.h"

VCMI_LIB_NAMESPACE_BEGIN

struct DLL_LINKAGE SaveLocalState : public CPackForServer
{
	JsonNode data;
	// Optional LLM lord runtime state update. Existing client UI calls leave
	// hasLlmState false and only update the normal local UI settings.
	bool hasLlmState = false;
	int llmMainHeroId = -1;
	std::vector<std::string> llmTaskFailures;
	bool llmLordActive = false;
	bool llmActivationLatched = false;
	int llmCurrentTurn = -1;
	int llmCallsThisTurn = 0;

	void visitTyped(ICPackVisitor & visitor) override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<CPackForServer &>(*this);
		h & data;
		h & hasLlmState;
		h & llmMainHeroId;
		h & llmTaskFailures;
		h & llmLordActive;
		h & llmActivationLatched;
		h & llmCurrentTurn;
		h & llmCallsThisTurn;
	}
};

VCMI_LIB_NAMESPACE_END
