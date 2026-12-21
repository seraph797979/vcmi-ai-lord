/*
 * LlmOptionsTab.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "OptionsTabBase.h"
#include "../widgets/TextControls.h"

#include <map>

/// Label that opens an explanation when clicked.
///
/// The hover tooltips of the lord toggles never showed up in game, so the
/// explanation is bound to a click instead: the checkbox toggles the value, the
/// caption next to it explains it.
class LlmDescriptionLabel : public CLabel
{
	std::string description;
	ColorRGBA normalColor;

public:
	LlmDescriptionLabel(const Point & position, const std::string & text, const std::string & description, const ColorRGBA & color);

	void clickPressed(const Point & cursorPosition) override;

	/// Dim the caption when its row cannot be changed; CLabel has no blocked state,
	/// so the colour is the only visible signal.
	void setDimmed(bool dimmed);
};

/// A weekday checkbox belonging to one of the two council modes.
struct LlmWeekdayRow
{
	const char * button;
	const char * label;
	const char * captionKey;
	const char * descriptionKey;
	int bit;
};

/// Separate lobby tab for the AI lord options.
///
/// Availability chain:
///   master switch off        -> every dependent row is disabled and dimmed
///   master on, alliance off  -> the alliance council stays disabled
///   master on, alliance on   -> everything is selectable
/// Rows that are not released yet (high reasoning, alliance, councils) stay disabled
/// in a shipped build and only open up when compiled from source.
class LlmOptionsTab : public OptionsTabBase
{
public:
	LlmOptionsTab();

	/// The tab that is currently on screen, or null. The option callbacks live in
	/// OptionsTabBase and cannot reach the lobby tab stack, so the tab registers
	/// itself here while it exists.
	static LlmOptionsTab * activeTab;

	/// Re-applies the enable/disable chain. Must run after any switch changes,
	/// not just once at construction, or the panel shows stale availability.
	void refreshAvailability();

private:
	/// Clickable replacements for the row captions, keyed by the original label name,
	/// kept alive by this tab.
	std::map<std::string, std::shared_ptr<LlmDescriptionLabel>> descriptionLabels;

	/// Last applied availability per row, so a redraw is only requested when the
	/// picture actually changes.
	std::map<std::string, bool> lastAvailability;

	void attachDescriptionLabels();
	void applyRow(const struct LlmSwitchRow & row, bool available, bool checked);
	void applyWeekdayRow(const LlmWeekdayRow & row, bool available, bool checked);
	void applyRowState(const char * button, const char * label, bool available, bool checked, bool sourceBuildOnly);
};
