/*
 * LlmOptionsTab.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include <map>
#include "LlmOptionsTab.h"
#include "../widgets/Images.h"
#include "../widgets/Buttons.h"
#include "../windows/InfoWindows.h"
#include "CSelectionBase.h"
#include "../../lib/StartInfo.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/texts/CGeneralTextHandler.h"

/// A switchable row: the checkbox, the caption next to it, and the explanation
/// shown when that caption is clicked.
struct LlmSwitchRow
{
	const char * button;
	const char * label;
	const char * captionKey;      ///< short text next to the checkbox
	const char * descriptionKey;  ///< text of the click popup
	bool needsMaster;             ///< row only usable while the master switch is on
	bool needsAlliance;           ///< row also needs alliance mode
};

namespace
{
/// Dimmed text colour for a row that cannot be changed. VCMI has no gray constant
/// in Colors, and a blocked button gives no visual feedback of its own.
const ColorRGBA DISABLED_TEXT_COLOR = { 128, 128, 128, ColorRGBA::ALPHA_OPAQUE };

/// Owned by the master switch: without the AI lord there is nothing to reason about.
const std::array<LlmSwitchRow, 2> MODE_ROWS = {{
	{ "buttonLlmModeDetect",    "label_buttonLlmModeDetect",    "vcmi.optionsTab.llmModeDetect.hover",    "vcmi.optionsTab.llmModeDetect.help",    true, false },
	{ "buttonLlmModeImmediate", "label_buttonLlmModeImmediate", "vcmi.optionsTab.llmModeImmediate.hover", "vcmi.optionsTab.llmModeImmediate.help", true, false },
}};

/// Nested one level deeper: an alliance council only means something inside an alliance.
const std::array<LlmSwitchRow, 2> ALLIANCE_ROWS = {{
	{ "buttonLlmAllianceMode", "label_buttonLlmAllianceMode", "vcmi.optionsTab.llmAllianceMode.hover", "vcmi.optionsTab.llmAllianceMode.help", true, false },
	{ "buttonLlmLordCouncil",  "label_buttonLlmLordCouncil",  "vcmi.optionsTab.llmLordCouncil.hover",  "vcmi.optionsTab.llmLordCouncil.help",  true, true  },
}};

/// Reasoning strength: one exclusive choice, owned by the master switch.
const std::array<LlmSwitchRow, 4> TIER_ROWS = {{
	{ "buttonLlmTierNone",   "label_buttonLlmTierNone",   "vcmi.optionsTab.llmTierNone.hover",         "vcmi.optionsTab.llmTierNone.help",         true, false },
	{ "buttonLlmTierLow",    "label_buttonLlmTierLow",    "vcmi.optionsTab.llmTierLow.hover",          "vcmi.optionsTab.llmTierLow.help",          true, false },
	{ "buttonLlmTierMedium", "label_buttonLlmTierMedium", "vcmi.optionsTab.llmTierMedium.hover",       "vcmi.optionsTab.llmTierMedium.help",       true, false },
	{ "buttonLlmTierHigh",   "label_buttonLlmTierHigh",   "vcmi.optionsTab.llmTierHighDisabled.hover", "vcmi.optionsTab.llmTierHighDisabled.help", true, false },
}};

/// Rows that stay switchable on their own.
const std::array<LlmSwitchRow, 2> FREE_ROWS = {{
	{ "buttonLlmLongTermMemory", "label_buttonLlmLongTermMemory", "vcmi.optionsTab.llmLongTermMemory.hover", "vcmi.optionsTab.llmLongTermMemory.help", false, false },
	{ "buttonLlmCouncilMode",    "label_buttonLlmCouncilMode",    "vcmi.optionsTab.llmCouncilMode.hover",    "vcmi.optionsTab.llmCouncilMode.help",    false, false },
}};

/// Weekday checkboxes. Bit 0 = Monday ... bit 6 = Sunday; the default mask
/// (1 << 6) therefore shows only Sunday checked. These rows are not in
/// SOURCE_BUILD_ONLY_ROWS: they follow their parent switch, which itself is
/// locked in a shipped build.
const std::array<LlmWeekdayRow, 7> LORD_COUNCIL_DAY_ROWS = {{
	{ "buttonLlmLordCouncilDay1", "label_buttonLlmLordCouncilDay1", "vcmi.optionsTab.llmWeekday1", "vcmi.optionsTab.llmLordCouncilDay.help", 0 },
	{ "buttonLlmLordCouncilDay2", "label_buttonLlmLordCouncilDay2", "vcmi.optionsTab.llmWeekday2", "vcmi.optionsTab.llmLordCouncilDay.help", 1 },
	{ "buttonLlmLordCouncilDay3", "label_buttonLlmLordCouncilDay3", "vcmi.optionsTab.llmWeekday3", "vcmi.optionsTab.llmLordCouncilDay.help", 2 },
	{ "buttonLlmLordCouncilDay4", "label_buttonLlmLordCouncilDay4", "vcmi.optionsTab.llmWeekday4", "vcmi.optionsTab.llmLordCouncilDay.help", 3 },
	{ "buttonLlmLordCouncilDay5", "label_buttonLlmLordCouncilDay5", "vcmi.optionsTab.llmWeekday5", "vcmi.optionsTab.llmLordCouncilDay.help", 4 },
	{ "buttonLlmLordCouncilDay6", "label_buttonLlmLordCouncilDay6", "vcmi.optionsTab.llmWeekday6", "vcmi.optionsTab.llmLordCouncilDay.help", 5 },
	{ "buttonLlmLordCouncilDay7", "label_buttonLlmLordCouncilDay7", "vcmi.optionsTab.llmWeekday7", "vcmi.optionsTab.llmLordCouncilDay.help", 6 },
}};

const std::array<LlmWeekdayRow, 7> COUNCIL_MODE_DAY_ROWS = {{
	{ "buttonLlmCouncilModeDay1", "label_buttonLlmCouncilModeDay1", "vcmi.optionsTab.llmWeekday1", "vcmi.optionsTab.llmCouncilModeDay.help", 0 },
	{ "buttonLlmCouncilModeDay2", "label_buttonLlmCouncilModeDay2", "vcmi.optionsTab.llmWeekday2", "vcmi.optionsTab.llmCouncilModeDay.help", 1 },
	{ "buttonLlmCouncilModeDay3", "label_buttonLlmCouncilModeDay3", "vcmi.optionsTab.llmWeekday3", "vcmi.optionsTab.llmCouncilModeDay.help", 2 },
	{ "buttonLlmCouncilModeDay4", "label_buttonLlmCouncilModeDay4", "vcmi.optionsTab.llmWeekday4", "vcmi.optionsTab.llmCouncilModeDay.help", 3 },
	{ "buttonLlmCouncilModeDay5", "label_buttonLlmCouncilModeDay5", "vcmi.optionsTab.llmWeekday5", "vcmi.optionsTab.llmCouncilModeDay.help", 4 },
	{ "buttonLlmCouncilModeDay6", "label_buttonLlmCouncilModeDay6", "vcmi.optionsTab.llmWeekday6", "vcmi.optionsTab.llmCouncilModeDay.help", 5 },
	{ "buttonLlmCouncilModeDay7", "label_buttonLlmCouncilModeDay7", "vcmi.optionsTab.llmWeekday7", "vcmi.optionsTab.llmCouncilModeDay.help", 6 },
}};

/// Rows that are built but not released. They are compiled in and the callback
/// resolves, but the switch stays off until a developer deliberately builds it.
/// Locked in code so editing the JSON by hand cannot hand them to players.
const std::array<const char *, 4> SOURCE_BUILD_ONLY_ROWS = {{
	"buttonLlmTierHigh",
	"buttonLlmCouncilMode",
	"buttonLlmAllianceMode",
	"buttonLlmLordCouncil",
}};

bool isSourceBuildOnly(const char * buttonName)
{
	for (const char * name : SOURCE_BUILD_ONLY_ROWS)
		if (std::string(name) == buttonName)
			return true;
	return false;
}

const LlmSwitchRow MASTER_ROW = {
	"buttonLlmLordEnabled", "label_buttonLlmLordEnabled", "vcmi.optionsTab.llmLordEnabled.hover", "vcmi.optionsTab.llmLordEnabled.help", false, false
};
}

LlmDescriptionLabel::LlmDescriptionLabel(const Point & position, const std::string & text,
	const std::string & description, const ColorRGBA & color)
	: CLabel(position.x, position.y, EFonts::FONT_SMALL, ETextAlignment::TOPLEFT, color, text)
	, description(description)
	, normalColor(color)
{
	addUsedEvents(LCLICK);
}

void LlmDescriptionLabel::clickPressed(const Point & cursorPosition)
{
	// Every caption explains itself, including a greyed one: that is where the
	// player learns why the row is greyed.
	// A normal modal window with an OK button: the right-click popup hides the
	// cursor and only closes via a right-drag, which has no path in the lobby.
	if (!description.empty())
		CInfoWindow::showInfoDialog(description, {});
}

void LlmDescriptionLabel::setDimmed(bool dimmed)
{
	setColor(dimmed ? DISABLED_TEXT_COLOR : normalColor);
}

LlmOptionsTab * LlmOptionsTab::activeTab = nullptr;

LlmOptionsTab::LlmOptionsTab()
	: OptionsTabBase(JsonPath::builtin("config/widgets/llmOptionsTab.json"))
{
	// The lobby rebuilds tabs freely; the newest instance is the one on screen.
	activeTab = this;
	if(auto textureCampaignOverdraw = widget<CFilledTexture>("textureCampaignOverdraw"))
		textureCampaignOverdraw->disable();

	attachDescriptionLabels();

	// Unreleased rows are locked in code, not only in the JSON.
	for (const char * name : SOURCE_BUILD_ONLY_ROWS)
		if (auto button = widget<CToggleButton>(name))
			button->block(true);

	refreshAvailability();
}

void LlmOptionsTab::attachDescriptionLabels()
{
	// Captions have to carry their own explanation, because the hover tooltips of
	// these toggles never showed up in game. The JSON caption is replaced by a
	// clickable one at the same place; the replacement is created inside
	// OBJECT_CONSTRUCTION so it is owned by this tab and drawn with it.
	OBJECT_CONSTRUCTION;

	auto replaceLabel = [this](const char * labelName, const char * captionKey, const char * descriptionKey) {
		auto label = widget<CLabel>(labelName);
		if (!label)
		{
			logGlobal->warn("LLM_TAB: caption '%s' is missing from the tab", labelName);
			return;
		}

		// This runs inside OBJECT_CONSTRUCTION: addChild will translate the new
		// label by the tab's own top-left corner. The JSON label position is
		// absolute, so hand over the tab-relative offset; after the adjustment it
		// lands exactly where the original label was.
		auto clickable = std::make_shared<LlmDescriptionLabel>(Point(label->pos.x - pos.x, label->pos.y - pos.y),
			LIBRARY->generaltexth->translate(captionKey),
			LIBRARY->generaltexth->translate(descriptionKey),
			label->color);

		// Hide the original only once a replacement exists, so a row never ends up
		// with no visible text.
		label->setEnabled(false);
		descriptionLabels[labelName] = clickable;
	};

	auto replaceOne = [&](const LlmSwitchRow & row) {
		replaceLabel(row.label, row.captionKey, row.descriptionKey);
	};
	auto replaceWeekday = [&](const LlmWeekdayRow & row) {
		replaceLabel(row.label, row.captionKey, row.descriptionKey);
	};

	replaceOne(MASTER_ROW);
	for (const auto & row : MODE_ROWS)
		replaceOne(row);
	for (const auto & row : ALLIANCE_ROWS)
		replaceOne(row);
	for (const auto & row : LORD_COUNCIL_DAY_ROWS)
		replaceWeekday(row);
	for (const auto & row : TIER_ROWS)
		replaceOne(row);
	for (const auto & row : FREE_ROWS)
		replaceOne(row);
	for (const auto & row : COUNCIL_MODE_DAY_ROWS)
		replaceWeekday(row);
}

void LlmOptionsTab::applyRow(const LlmSwitchRow & row, bool available, bool checked)
{
	applyRowState(row.button, row.label, available, checked, isSourceBuildOnly(row.button));
}

void LlmOptionsTab::applyWeekdayRow(const LlmWeekdayRow & row, bool available, bool checked)
{
	// Weekday rows follow their parent switch; the parent itself carries the
	// source-only lock, so these children are normal rows.
	applyRowState(row.button, row.label, available, checked, false);
}

void LlmOptionsTab::applyRowState(const char * buttonName, const char * labelName, bool available, bool checked, bool sourceBuildOnly)
{
	// A row is genuinely usable only when its dependency is met AND it has been
	// released from the source-only lock. Locked rows must read as grey and carry
	// no checkmark, otherwise a player cannot tell a locked row from a live one.
	const bool released = available && !sourceBuildOnly;

	// block() only stops event delivery and does not change how the row looks, so
	// the dimmed caption is what actually communicates the disabled state.
	if (auto button = widget<CToggleButton>(buttonName))
	{
		// Sync the checkbox to the stored data before touching the blocked state:
		// setSelectedSilent changes the picture, so it has to run first or it would
		// undo the block. A locked or unavailable row must never keep a checkmark.
		const bool showChecked = checked && released;
		if (button->isSelected() != showChecked)
			button->setSelectedSilent(showChecked);

		if (button->isBlocked() != !released)
			button->block(!released);
	}

	const auto replacement = descriptionLabels.find(labelName);
	if (replacement != descriptionLabels.end() && replacement->second)
		replacement->second->setDimmed(!released);

	// The redraw trigger tracks availability, which callers build the same way.
	// The source-only lock is fixed for the whole session, so availability is what
	// actually flips at runtime and is enough to know when the grey state changes.
	lastAvailability[labelName] = available;
}

void LlmOptionsTab::refreshAvailability()
{
	// Re-evaluated after every switch change, not only at construction, so the
	// panel always reflects what can actually be selected right now.
	if (!SEL || !SEL->getStartInfo())
		return;

	const auto & options = SEL->getStartInfo()->extraOptionsInfo;
	const bool masterOn = options.llmLordEnabled;
	const bool allianceOn = masterOn && options.llmAllianceMode;

	// Captions dim from what the choice depends on; the checkbox itself additionally
	// stays locked for unreleased rows. The two are tracked separately so a change
	// in either one triggers a repaint.
	std::map<std::string, bool> wanted;

	applyRow(MASTER_ROW, true, masterOn);
	wanted[MASTER_ROW.label] = true;

	for (const auto & row : MODE_ROWS)
	{
		const std::string name = row.button;
		const bool checked = masterOn && (name == "buttonLlmModeDetect"
			? options.llmMode == ELlmLordMode::DETECT
			: options.llmMode == ELlmLordMode::IMMEDIATE);
		applyRow(row, masterOn, checked);
		wanted[row.label] = masterOn;
	}
	for (const auto & row : ALLIANCE_ROWS)
	{
		const std::string name = row.button;
		const bool available = row.needsAlliance ? allianceOn : masterOn;
		const bool checked = available && (name == "buttonLlmAllianceMode"
			? options.llmAllianceMode
			: options.llmLordCouncil);
		applyRow(row, available, checked);
		wanted[row.label] = available;
	}
	const bool lordCouncilDaysAvailable = allianceOn && options.llmLordCouncil
		&& !isSourceBuildOnly("buttonLlmLordCouncil");
	for (const auto & row : LORD_COUNCIL_DAY_ROWS)
	{
		const bool checked = ((options.llmLordCouncilDays >> row.bit) & 1) != 0;
		applyWeekdayRow(row, lordCouncilDaysAvailable, checked);
		wanted[row.label] = lordCouncilDaysAvailable;
	}
	for (const auto & row : TIER_ROWS)
	{
		const std::string name = row.button;
		const bool checked = masterOn && (name == "buttonLlmTierNone"
			? options.llmTier == ELlmReasoningTier::NONE
			: name == "buttonLlmTierLow"
				? options.llmTier == ELlmReasoningTier::WEAK
				: name == "buttonLlmTierMedium"
					? options.llmTier == ELlmReasoningTier::MEDIUM
					: options.llmTier == ELlmReasoningTier::STRONG);
		applyRow(row, masterOn, checked);
		wanted[row.label] = masterOn;
	}
	for (const auto & row : FREE_ROWS)
	{
		const std::string name = row.button;
		const bool checked = name == "buttonLlmLongTermMemory"
			? options.llmLongTermMemory
			: options.llmCouncilMode;
		applyRow(row, true, checked);
		wanted[row.label] = true;
	}
	const bool councilDaysAvailable = options.llmCouncilMode
		&& !isSourceBuildOnly("buttonLlmCouncilMode");
	for (const auto & row : COUNCIL_MODE_DAY_ROWS)
	{
		const bool checked = ((options.llmCouncilModeDays >> row.bit) & 1) != 0;
		applyWeekdayRow(row, councilDaysAvailable, checked);
		wanted[row.label] = councilDaysAvailable;
	}

	if (wanted != lastAvailability)
	{
		lastAvailability = wanted;
		redraw();
	}
}
