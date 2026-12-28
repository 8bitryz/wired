/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_material_you_palette.h"

#include "tests/test_named_checks.hpp"

#include <QtCore/QFile>

#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using namespace WiredGram::MaterialYou;

constexpr auto kExtremeSeeds = std::array<Argb, 7>{
	0xFF66C28BU,
	0xFFFFFF00U,
	0xFFFF0000U,
	0xFF001144U,
	0xFF0A0A0AU,
	0xFFF7F7F7U,
	0xFF808080U,
};

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] double IndependentLuminance(Argb argb) {
	const auto channel = [](int c) {
		const auto v = c / 255.0;
		return (v <= 0.03928)
			? (v / 12.92)
			: std::pow((v + 0.055) / 1.055, 2.4);
	};
	return 0.2126 * channel(int((argb >> 16) & 0xFFU))
		+ 0.7152 * channel(int((argb >> 8) & 0xFFU))
		+ 0.0722 * channel(int(argb & 0xFFU));
}

[[nodiscard]] Argb CompositeOverBg(Argb fg, Argb bg) {
	const auto a = int((fg >> 24) & 0xFFU);
	if (a == 255) {
		return fg;
	}
	const auto t = a / 255.0;
	const auto mix = [&](int f, int b) {
		return Argb(std::clamp(int(std::round(f * t + b * (1.0 - t))), 0, 255));
	};
	return 0xFF000000U
		| (mix(int((fg >> 16) & 0xFFU), int((bg >> 16) & 0xFFU)) << 16)
		| (mix(int((fg >> 8) & 0xFFU), int((bg >> 8) & 0xFFU)) << 8)
		| mix(int(fg & 0xFFU), int(bg & 0xFFU));
}

[[nodiscard]] std::optional<Argb> ParseHexColor(std::string_view token) {
	if (token.empty()
		|| token[0] != '#'
		|| (token.size() != 7 && token.size() != 9)) {
		return std::nullopt;
	}
	const auto hexByte = [&](size_t pos) -> int {
		const auto digit = [](char ch) -> int {
			if (ch >= '0' && ch <= '9') {
				return ch - '0';
			}
			if (ch >= 'a' && ch <= 'f') {
				return ch - 'a' + 10;
			}
			if (ch >= 'A' && ch <= 'F') {
				return ch - 'A' + 10;
			}
			return -1;
		};
		const auto hi = digit(token[pos]);
		const auto lo = digit(token[pos + 1]);
		return (hi < 0 || lo < 0) ? -1 : (hi * 16 + lo);
	};
	const auto r = hexByte(1);
	const auto g = hexByte(3);
	const auto b = hexByte(5);
	const auto a = (token.size() == 9) ? hexByte(7) : 255;
	if (r < 0 || g < 0 || b < 0 || a < 0) {
		return std::nullopt;
	}
	return (Argb(a) << 24)
		| (Argb(r) << 16)
		| (Argb(g) << 8)
		| Argb(b);
}

[[nodiscard]] std::string_view Trim(std::string_view text) {
	while (!text.empty()
		&& (text.front() == ' '
			|| text.front() == '\t'
			|| text.front() == '\r'
			|| text.front() == '\n')) {
		text.remove_prefix(1);
	}
	while (!text.empty()
		&& (text.back() == ' '
			|| text.back() == '\t'
			|| text.back() == '\r'
			|| text.back() == '\n')) {
		text.remove_suffix(1);
	}
	return text;
}

class TestPalette final {
public:
	bool loadSchema(const QString &path);

	void setColor(QLatin1String name, uchar r, uchar g, uchar b, uchar a);

	[[nodiscard]] bool contains(std::string_view key) const;
	[[nodiscard]] Argb color(std::string_view key) const;
	[[nodiscard]] size_t size() const;
	[[nodiscard]] uint64 identity() const;
	[[nodiscard]] const std::vector<std::string> &unknownKeys() const;

private:
	std::map<std::string, Argb, std::less<>> _colors;
	std::vector<std::string> _unknownKeys;
	uint64 _identity = 1;

};

bool TestPalette::loadSchema(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const auto content = file.readAll().toStdString();
	auto pos = size_t(0);
	while (pos < content.size()) {
		const auto end = content.find('\n', pos);
		auto line = std::string_view(
			content.data() + pos,
			(end == std::string::npos) ? (content.size() - pos) : (end - pos));
		pos = (end == std::string::npos) ? content.size() : (end + 1);

		const auto comment = line.find("//");
		if (comment != std::string_view::npos) {
			line = line.substr(0, comment);
		}
		line = Trim(line);
		if (line.empty()) {
			continue;
		}
		const auto colon = line.find(':');
		const auto semi = line.find(';');
		if (colon == std::string_view::npos
			|| semi == std::string_view::npos
			|| semi < colon) {
			continue;
		}
		const auto key = Trim(line.substr(0, colon));
		auto value = Trim(line.substr(colon + 1, semi - colon - 1));
		const auto pipe = value.find('|');
		if (pipe != std::string_view::npos) {
			value = Trim(value.substr(0, pipe));
		}
		if (const auto parsed = ParseHexColor(value)) {
			_colors.emplace(std::string(key), *parsed);
		} else {
			const auto it = _colors.find(value);
			if (it == _colors.end()) {
				return false;
			}
			_colors.emplace(std::string(key), it->second);
		}
	}
	_identity = 1;
	return !_colors.empty();
}

void TestPalette::setColor(
		QLatin1String name,
		uchar r,
		uchar g,
		uchar b,
		uchar a) {
	const auto key = std::string_view(name.data(), size_t(name.size()));
	const auto it = _colors.find(key);
	if (it == _colors.end()) {
		_unknownKeys.emplace_back(key);
		return;
	}
	it->second = (Argb(a) << 24)
		| (Argb(r) << 16)
		| (Argb(g) << 8)
		| Argb(b);
	++_identity;
}

bool TestPalette::contains(std::string_view key) const {
	return _colors.find(key) != _colors.end();
}

Argb TestPalette::color(std::string_view key) const {
	const auto it = _colors.find(key);
	return (it != _colors.end()) ? it->second : 0U;
}

size_t TestPalette::size() const {
	return _colors.size();
}

uint64 TestPalette::identity() const {
	return _identity;
}

const std::vector<std::string> &TestPalette::unknownKeys() const {
	return _unknownKeys;
}

[[nodiscard]] QString PaletteSchemaPath() {
	return QString::fromUtf8(WIREDGRAM_TELEGRAM_ROOT)
		+ u"/lib_ui/ui/colors.palette"_q;
}

[[nodiscard]] QString CheckContrastRatioMath() {
	const auto bw = ContrastRatio(0xFF000000U, 0xFFFFFFFFU);
	const auto wb = ContrastRatio(0xFFFFFFFFU, 0xFF000000U);
	const auto same = ContrastRatio(0xFF66C28BU, 0xFF66C28BU);
	const auto halfWhiteOnBlack = ContrastRatio(0x80FFFFFFU, 0xFF000000U);
	const auto clearOnWhite = ContrastRatio(0x00000000U, 0xFFFFFFFFU);
	const auto grayOnWhite = ContrastRatio(0xFF767676U, 0xFFFFFFFFU);

	return FirstFailure({
		ExpectTrue("black on white is ~21", std::abs(bw - 21.0) < 0.05),
		ExpectTrue(
			"contrast is symmetric for opaque colors",
			std::abs(bw - wb) < 1e-6),
		ExpectTrue(
			"identical colors have ratio 1.0",
			std::abs(same - 1.0) < 1e-6),
		ExpectTrue(
			"50% white over black composites to mid-gray contrast",
			halfWhiteOnBlack > 4.5 && halfWhiteOnBlack < 6.0),
		ExpectTrue(
			"fully transparent foreground has ratio 1.0",
			std::abs(clearOnWhite - 1.0) < 1e-6),
		ExpectTrue(
			"#767676 on white passes WCAG AA 4.5",
			grayOnWhite >= 4.5 && grayOnWhite < 4.65),
	});
}

[[nodiscard]] QString CheckSchemeTokensAcrossExtremeHues() {
	for (const auto seed : kExtremeSeeds) {
		const auto light = BuildSchemeTokens({
			.seed = seed,
			.dark = false,
			.contrastLevel = kNormalContrastLevel,
		});
		const auto dark = BuildSchemeTokens({
			.seed = seed,
			.dark = true,
			.contrastLevel = kNormalContrastLevel,
		});
		if (IndependentLuminance(light.surface) <= 0.7) {
			return u"light surface too dark for seed"_q;
		}
		if (IndependentLuminance(dark.surface) >= 0.08) {
			return u"dark surface too light for seed"_q;
		}
		if (light.surfaceContainerLowest == light.surfaceContainerHighest) {
			return u"light surface hierarchy collapsed"_q;
		}
		if (dark.surfaceContainerLowest == dark.surfaceContainerHighest) {
			return u"dark surface hierarchy collapsed"_q;
		}
		if (((light.error >> 24) & 0xFFU) != 0xFFU
			|| ((dark.error >> 24) & 0xFFU) != 0xFFU) {
			return u"error token not opaque"_q;
		}
		if (ContrastRatio(light.onPrimary, light.primary) < 3.0
			|| ContrastRatio(dark.onPrimary, dark.primary) < 3.0) {
			return u"primary/onPrimary contrast too weak"_q;
		}
	}

	const auto greenLight = BuildSchemeTokens({
		.seed = kDefaultSeedArgb,
		.dark = false,
		.contrastLevel = kNormalContrastLevel,
	});
	const auto greenDark = BuildSchemeTokens({
		.seed = kDefaultSeedArgb,
		.dark = true,
		.contrastLevel = kNormalContrastLevel,
	});
	return FirstFailure({
		ExpectTrue(
			"light primary != secondary",
			greenLight.primary != greenLight.secondary),
		ExpectTrue(
			"light primary != tertiary",
			greenLight.primary != greenLight.tertiary),
		ExpectTrue(
			"light secondary != tertiary",
			greenLight.secondary != greenLight.tertiary),
		ExpectTrue(
			"dark primary != secondary",
			greenDark.primary != greenDark.secondary),
		ExpectTrue(
			"dark primary != tertiary",
			greenDark.primary != greenDark.tertiary),
	});
}

[[nodiscard]] QString CheckSchemeTokensHighContrastStronger() {
	for (const auto dark : { false, true }) {
		const auto normal = BuildSchemeTokens({
			.seed = kDefaultSeedArgb,
			.dark = dark,
			.contrastLevel = kNormalContrastLevel,
		});
		const auto high = BuildSchemeTokens({
			.seed = kDefaultSeedArgb,
			.dark = dark,
			.contrastLevel = kHighContrastLevel,
		});
		if (ContrastRatio(high.onSurfaceVariant, high.surface)
			<= ContrastRatio(normal.onSurfaceVariant, normal.surface)) {
			return u"high contrast did not strengthen onSurfaceVariant/surface"_q;
		}
		if (ContrastRatio(high.primary, high.surface)
			<= ContrastRatio(normal.primary, normal.surface)) {
			return u"high contrast did not strengthen primary/surface"_q;
		}
	}
	return QString();
}

[[nodiscard]] QString CheckSchemaCompletenessAndIdentity() {
	auto palette = TestPalette();
	if (!palette.loadSchema(PaletteSchemaPath())) {
		return u"failed to parse colors.palette schema"_q;
	}
	if (palette.size() < 587) {
		return u"unexpected colors.palette key count"_q;
	}

	const auto initialIdentity = palette.identity();
	const auto generated = GeneratePalette({
		.seed = kDefaultSeedArgb,
		.dark = false,
		.contrastLevel = kNormalContrastLevel,
	});
	const auto appliedCount = ApplyGeneratedPalette(palette, generated);

	auto seen = std::set<std::string_view>();
	auto duplicateKey = QString();
	for (const auto &entry : generated.overrides) {
		if (!seen.insert(entry.key).second) {
			duplicateKey = QString::fromUtf8(
				entry.key.data(),
				int(entry.key.size()));
			break;
		}
	}

	auto unknownReport = QString();
	if (!palette.unknownKeys().empty()) {
		unknownReport = u"unknown key: "_q
			+ QString::fromStdString(palette.unknownKeys().front());
	}

	auto secondPalette = TestPalette();
	if (!secondPalette.loadSchema(PaletteSchemaPath())) {
		return u"failed to parse second colors.palette schema"_q;
	}
	const auto appliedDark = ApplyMaterialYouPalette(secondPalette, {
		.seed = kDefaultSeedArgb,
		.dark = true,
		.contrastLevel = kNormalContrastLevel,
	});

	return FirstFailure({
		ExpectTrue("overrides non-empty", generated.overrides.size() >= 150),
		ExpectTrue(
			"applied count matches overrides",
			appliedCount == int(generated.overrides.size())),
		ExpectTrue("no duplicate override keys", duplicateKey.isEmpty()),
		unknownReport,
		ExpectTrue(
			"all 587+ schema keys remain populated",
			palette.size() >= 587),
		ExpectTrue(
			"palette identity advanced on every write",
			palette.identity() == initialIdentity + generated.overrides.size()),
		ExpectTrue(
			"default light chat background opaque and light",
			((generated.defaultChatBackground >> 24) & 0xFFU) == 0xFFU
				&& IndependentLuminance(generated.defaultChatBackground) > 0.7),
		ExpectTrue(
			"default dark chat background opaque and dark",
			((appliedDark.defaultChatBackground >> 24) & 0xFFU) == 0xFFU
				&& IndependentLuminance(appliedDark.defaultChatBackground) < 0.08),
		ExpectTrue(
			"second palette had no unknown keys",
			secondPalette.unknownKeys().empty()),
	});
}

[[nodiscard]] QString CheckProtectedSemanticTokensPreserved() {
	auto basePalette = TestPalette();
	if (!basePalette.loadSchema(PaletteSchemaPath())) {
		return u"failed to parse colors.palette schema"_q;
	}

	const auto requiredProtected = std::vector<std::string_view>{
		"historyPeer1NameFg",
		"historyPeer1NameFgSelected",
		"historyPeer1UserpicBg",
		"historyPeer1UserpicBg2",
		"historyPeer4NameFg",
		"historyPeer8UserpicBg2",
		"historyPeerSavedMessagesBg",
		"historyPeerSavedMessagesBg2",
		"msgFile1Bg",
		"msgFile2BgDark",
		"msgFile3BgOver",
		"msgFile4BgSelected",
		"mediaviewFileRedCornerFg",
		"mediaviewFileYellowCornerFg",
		"mediaviewFileGreenCornerFg",
		"mediaviewFileBlueCornerFg",
		"settingsIconBg1",
		"settingsIconBg2",
		"settingsIconBg6",
		"settingsIconBgArchive",
		"settingsIconFg",
		"premiumButtonBg1",
		"premiumButtonBg2",
		"premiumButtonBg3",
		"premiumButtonFg",
		"premiumIconBg1",
		"premiumIconBg2",
		"premiumIconBg3",
		"stickerPanPremium1",
		"stickerPanPremium2",
		"creditsBg1",
		"creditsBg2",
		"creditsBg3",
		"creditsFg",
		"creditsStroke",
		"callIconFg",
		"callAnswerBg",
		"callHangupBg",
		"botKbSuccessBg",
		"botKbDangerBg",
		"botKbInlineSuccessBg",
		"botKbInlineDangerBg",
		"boxTextFgGood",
		"secretChatFg",
	};

	for (const auto key : requiredProtected) {
		if (!basePalette.contains(key)) {
			return u"required protected key missing from schema: "_q
				+ QString::fromUtf8(key.data(), int(key.size()));
		}
		if (!IsProtectedSemanticKey(key)) {
			return u"required key missing from ProtectedSemanticKeys: "_q
				+ QString::fromUtf8(key.data(), int(key.size()));
		}
	}

	for (const auto key : ProtectedSemanticKeys()) {
		if (!basePalette.contains(key)) {
			return u"ProtectedSemanticKeys contains unknown key: "_q
				+ QString::fromUtf8(key.data(), int(key.size()));
		}
	}

	for (const auto dark : { false, true }) {
		for (const auto seed : kExtremeSeeds) {
			auto working = TestPalette();
			if (!working.loadSchema(PaletteSchemaPath())) {
				return u"failed to reload schema"_q;
			}
			const auto generated = ApplyMaterialYouPalette(working, {
				.seed = seed,
				.dark = dark,
				.contrastLevel = kNormalContrastLevel,
			});
			for (const auto &entry : generated.overrides) {
				if (IsProtectedSemanticKey(entry.key)) {
					return u"generator overwrote protected key: "_q
						+ QString::fromUtf8(entry.key.data(), int(entry.key.size()));
				}
			}
			for (const auto key : ProtectedSemanticKeys()) {
				if (working.color(key) != basePalette.color(key)) {
					return u"protected key drifted from base: "_q
						+ QString::fromUtf8(key.data(), int(key.size()));
				}
			}
		}
	}
	return QString();
}

[[nodiscard]] QString CheckReadabilityFloorsAcrossExtremeHues() {
	struct PairRule {
		std::string_view fg;
		std::string_view bg;
		double minContrast = 4.5;
	};
	const auto rules = std::vector<PairRule>{
		{ "windowFg", "windowBg", 4.5 },
		{ "windowFgOver", "windowBgOver", 4.5 },
		{ "windowBoldFg", "windowBg", 4.5 },
		{ "windowSubTextFg", "windowBg", 4.5 },
		{ "windowActiveTextFg", "windowBg", 4.5 },
		{ "activeButtonFg", "activeButtonBg", 4.5 },
		{ "activeButtonFgOver", "activeButtonBgOver", 4.5 },
		{ "lightButtonFg", "lightButtonBg", 4.5 },
		{ "lightButtonFgOver", "lightButtonBgOver", 4.5 },
		{ "attentionButtonFg", "windowBg", 4.5 },
		{ "attentionButtonFgOver", "attentionButtonBgOver", 4.5 },
		{ "dialogsNameFg", "dialogsBg", 4.5 },
		{ "dialogsTextFg", "dialogsBg", 4.5 },
		{ "dialogsNameFgActive", "dialogsBgActive", 4.5 },
		{ "dialogsTextFgActive", "dialogsBgActive", 4.5 },
		{ "dialogsDateFgActive", "dialogsBgActive", 4.5 },
		{ "dialogsUnreadFg", "dialogsUnreadBg", 4.5 },
		{ "dialogsUnreadFg", "dialogsUnreadBgMuted", 4.5 },
		{ "sideBarTextFg", "sideBarBg", 4.5 },
		{ "sideBarTextFgActive", "sideBarBgActive", 4.5 },
		{ "historyTextInFg", "msgInBg", 4.5 },
		{ "historyTextInFgSelected", "msgInBgSelected", 4.5 },
		{ "historyTextOutFg", "msgOutBg", 4.5 },
		{ "historyTextOutFgSelected", "msgOutBgSelected", 4.5 },
		{ "historyLinkInFg", "msgInBg", 4.5 },
		{ "historyLinkOutFg", "msgOutBg", 4.5 },
		{ "historyComposeAreaFg", "historyComposeAreaBg", 4.5 },
		{ "tooltipFg", "tooltipBg", 4.5 },
		{ "callBarFg", "callBarBg", 4.5 },
		{ "callBarFg", "callBarBgMuted", 4.5 },
		{ "mainMenuCloudFg", "mainMenuCloudBg", 4.5 },
		{ "menuIconFg", "windowBg", 3.0 },
		{ "menuIconFgOver", "windowBgOver", 3.0 },
		{ "sideBarIconFg", "sideBarBg", 3.0 },
		{ "sideBarIconFgActive", "sideBarBgActive", 3.0 },
		{ "historySendIconFg", "historyComposeAreaBg", 3.0 },
		{ "historyFileInIconFg", "msgFileInBg", 3.0 },
		{ "historyFileOutIconFg", "msgFileOutBg", 3.0 },
	};

	for (const auto dark : { false, true }) {
		const auto bubbleSubFloor = dark ? 3.0 : 2.5;
		for (const auto seed : kExtremeSeeds) {
			auto palette = TestPalette();
			if (!palette.loadSchema(PaletteSchemaPath())) {
				return u"failed to load schema"_q;
			}
			const auto generated = ApplyMaterialYouPalette(palette, {
				.seed = seed,
				.dark = dark,
				.contrastLevel = kNormalContrastLevel,
			});
			for (const auto &rule : rules) {
				const auto ratio = ContrastRatio(
					palette.color(rule.fg),
					palette.color(rule.bg));
				if (ratio < rule.minContrast) {
					return u"contrast below floor for "_q
						+ QString::fromUtf8(rule.fg.data(), int(rule.fg.size()))
						+ u" on "_q
						+ QString::fromUtf8(rule.bg.data(), int(rule.bg.size()));
				}
			}
			const auto toastBg = CompositeOverBg(
				palette.color("toastBg"),
				palette.color("windowBg"));
			if (ContrastRatio(palette.color("toastFg"), toastBg) < 4.5) {
				return u"toastFg/toastBg contrast below 4.5"_q;
			}
			const auto serviceBg = CompositeOverBg(
				palette.color("msgServiceBg"),
				generated.defaultChatBackground);
			if (ContrastRatio(palette.color("msgServiceFg"), serviceBg) < 4.5) {
				return u"msgServiceFg/msgServiceBg contrast below 4.5"_q;
			}
			const auto mediaPillBg = CompositeOverBg(
				palette.color("msgDateImgBg"),
				0xFF202020U);
			if (ContrastRatio(palette.color("msgDateImgFg"), mediaPillBg) < 4.5) {
				return u"msgDateImgFg contrast on dark media pill below 4.5"_q;
			}
			if (palette.color("msgInBgSelected") == palette.color("msgInBg")
				|| palette.color("msgOutBgSelected") == palette.color("msgOutBg")) {
				return u"selected bubble background equals unselected"_q;
			}
			if (ContrastRatio(palette.color("msgInDateFg"), palette.color("msgInBg"))
					< bubbleSubFloor
				|| ContrastRatio(palette.color("msgOutDateFg"), palette.color("msgOutBg"))
					< bubbleSubFloor
				|| ContrastRatio(palette.color("msgInServiceFg"), palette.color("msgInBg"))
					< bubbleSubFloor
				|| ContrastRatio(palette.color("msgOutServiceFg"), palette.color("msgOutBg"))
					< bubbleSubFloor) {
				return u"bubble secondary role contrast below floor"_q;
			}
		}
	}
	return QString();
}

[[nodiscard]] QString CheckGeneratedPaletteHighContrastStronger() {
	for (const auto dark : { false, true }) {
		auto normalPalette = TestPalette();
		auto highPalette = TestPalette();
		if (!normalPalette.loadSchema(PaletteSchemaPath())
			|| !highPalette.loadSchema(PaletteSchemaPath())) {
			return u"failed to load schema"_q;
		}
		const auto normalGenerated = ApplyMaterialYouPalette(normalPalette, {
			.seed = kDefaultSeedArgb,
			.dark = dark,
			.contrastLevel = kNormalContrastLevel,
		});
		const auto highGenerated = ApplyMaterialYouPalette(highPalette, {
			.seed = kDefaultSeedArgb,
			.dark = dark,
			.contrastLevel = kHighContrastLevel,
		});

		const auto normalSub = ContrastRatio(
			normalPalette.color("windowSubTextFg"),
			normalPalette.color("windowBg"));
		const auto highSub = ContrastRatio(
			highPalette.color("windowSubTextFg"),
			highPalette.color("windowBg"));
		const auto normalActive = ContrastRatio(
			normalPalette.color("windowActiveTextFg"),
			normalPalette.color("windowBg"));
		const auto highActive = ContrastRatio(
			highPalette.color("windowActiveTextFg"),
			highPalette.color("windowBg"));
		const auto normalButton = ContrastRatio(
			normalPalette.color("activeButtonFg"),
			normalPalette.color("activeButtonBg"));
		const auto highButton = ContrastRatio(
			highPalette.color("activeButtonFg"),
			highPalette.color("activeButtonBg"));
		const auto normalOutBubbleSep = ContrastRatio(
			normalPalette.color("msgOutBg"),
			normalGenerated.defaultChatBackground);
		const auto highOutBubbleSep = ContrastRatio(
			highPalette.color("msgOutBg"),
			highGenerated.defaultChatBackground);
		const auto highOutText = ContrastRatio(
			highPalette.color("historyTextOutFg"),
			highPalette.color("msgOutBg"));

		if (highSub <= normalSub) {
			return u"high contrast windowSubTextFg not stronger than normal"_q;
		}
		if (highActive <= normalActive) {
			return u"high contrast windowActiveTextFg not stronger than normal"_q;
		}
		if (highButton <= normalButton) {
			return u"high contrast activeButtonFg not stronger than normal"_q;
		}
		if (highOutBubbleSep <= normalOutBubbleSep) {
			return u"high contrast msgOutBg separation not stronger than normal"_q;
		}
		if (highOutText < 6.0) {
			return u"high contrast historyTextOutFg below 6.0"_q;
		}
	}
	return QString();
}

[[nodiscard]] QString CheckWallpaperQuantizationEmptyAndAchromatic() {
	const auto emptyPixels = std::vector<Argb>();
	const auto transparentPixels = std::vector<Argb>(256, 0x00FF2244U);
	const auto blackPixels = std::vector<Argb>(256, 0xFF000000U);
	const auto whitePixels = std::vector<Argb>(256, 0xFFFFFFFFU);
	const auto grayPixels = std::vector<Argb>(256, 0xFF808080U);
	auto grayscaleGradient = std::vector<Argb>();
	grayscaleGradient.reserve(256);
	for (auto i = 0; i < 256; ++i) {
		const auto v = Argb(i);
		grayscaleGradient.push_back(0xFF000000U | (v << 16) | (v << 8) | v);
	}

	const auto emerald = std::vector<Argb>(64, 0xFF2EB872U);

	return FirstFailure({
		ExpectTrue(
			"empty pixels yields no suggestions",
			ExtractSeedColorsFromPixels(emptyPixels).empty()),
		ExpectTrue(
			"empty pixels yields nullopt seed",
			!QuantizeWallpaperSeed(emptyPixels).has_value()),
		ExpectTrue(
			"zero maxColors yields no suggestions",
			ExtractSeedColorsFromPixels(emerald, 0, 4).empty()),
		ExpectTrue(
			"zero desired yields no suggestions",
			ExtractSeedColorsFromPixels(emerald, 128, 0).empty()),
		ExpectTrue(
			"fully transparent pixels yield nullopt",
			!QuantizeWallpaperSeed(transparentPixels).has_value()),
		ExpectTrue(
			"pure black yields nullopt",
			!QuantizeWallpaperSeed(blackPixels).has_value()),
		ExpectTrue(
			"pure white yields nullopt",
			!QuantizeWallpaperSeed(whitePixels).has_value()),
		ExpectTrue(
			"neutral gray yields nullopt",
			!QuantizeWallpaperSeed(grayPixels).has_value()),
		ExpectTrue(
			"grayscale gradient yields no suggestions",
			ExtractSeedColorsFromPixels(grayscaleGradient).empty()),
		ExpectTrue(
			"grayscale gradient yields nullopt seed",
			!QuantizeWallpaperSeed(grayscaleGradient).has_value()),
	});
}

[[nodiscard]] QString CheckWallpaperQuantizationChromaticImages() {
	const auto red = [](Argb c) { return int((c >> 16) & 0xFFU); };
	const auto green = [](Argb c) { return int((c >> 8) & 0xFFU); };
	const auto blue = [](Argb c) { return int(c & 0xFFU); };
	const auto alpha = [](Argb c) { return int((c >> 24) & 0xFFU); };

	const auto emeraldImage = std::vector<Argb>(512, 0xFF2EB872U);
	const auto crimsonImage = std::vector<Argb>(512, 0xFFD93848U);
	const auto sapphireImage = std::vector<Argb>(512, 0xFF2B6CE6U);

	const auto emeraldSeed = QuantizeWallpaperSeed(emeraldImage);
	const auto emeraldSeedRepeat = QuantizeWallpaperSeed(emeraldImage);
	const auto crimsonSeed = QuantizeWallpaperSeed(crimsonImage);
	const auto sapphireSeed = QuantizeWallpaperSeed(sapphireImage);

	auto multiHueImage = std::vector<Argb>();
	multiHueImage.reserve(1000);
	multiHueImage.insert(multiHueImage.end(), 450, 0xFF1F9D8BU);
	multiHueImage.insert(multiHueImage.end(), 250, 0xFFE0644AU);
	multiHueImage.insert(multiHueImage.end(), 150, 0xFF6B5CE7U);
	multiHueImage.insert(multiHueImage.end(), 150, 0xFF888888U);

	const auto multiSuggestions = ExtractSeedColorsFromPixels(
		multiHueImage,
		kDefaultWallpaperMaxColors,
		kDefaultWallpaperSuggestionCount);
	const auto singleSuggestion = ExtractSeedColorsFromPixels(
		multiHueImage,
		kDefaultWallpaperMaxColors,
		1);
	const auto multiTopSeed = QuantizeWallpaperSeed(multiHueImage);

	return FirstFailure({
		ExpectTrue("emerald seed extracted", emeraldSeed.has_value()),
		ExpectTrue(
			"emerald seed deterministic",
			emeraldSeed.has_value()
				&& emeraldSeedRepeat.has_value()
				&& *emeraldSeed == *emeraldSeedRepeat),
		ExpectTrue(
			"emerald seed opaque and green-dominant",
			emeraldSeed.has_value()
				&& alpha(*emeraldSeed) == 255
				&& green(*emeraldSeed) > red(*emeraldSeed) + 40
				&& green(*emeraldSeed) > blue(*emeraldSeed) + 20),
		ExpectTrue(
			"crimson seed opaque and red-dominant",
			crimsonSeed.has_value()
				&& alpha(*crimsonSeed) == 255
				&& red(*crimsonSeed) > green(*crimsonSeed) + 60
				&& red(*crimsonSeed) > blue(*crimsonSeed) + 60),
		ExpectTrue(
			"sapphire seed opaque and blue-dominant",
			sapphireSeed.has_value()
				&& alpha(*sapphireSeed) == 255
				&& blue(*sapphireSeed) > red(*sapphireSeed) + 60
				&& blue(*sapphireSeed) > green(*sapphireSeed) + 40),
		ExpectTrue(
			"multi-hue image returns multiple distinct suggestions",
			multiSuggestions.size() >= 2
				&& multiSuggestions.size() <= size_t(kDefaultWallpaperSuggestionCount)
				&& multiSuggestions[0] != multiSuggestions[1]),
		ExpectTrue(
			"desired=1 caps suggestions to 1",
			singleSuggestion.size() == 1),
		ExpectTrue(
			"QuantizeWallpaperSeed matches top suggestion",
			multiTopSeed.has_value()
				&& !multiSuggestions.empty()
				&& *multiTopSeed == multiSuggestions.front()),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{ "material-you.contrast-ratio-math", CheckContrastRatioMath },
		{
			"material-you.scheme-tokens-extreme-hues",
			CheckSchemeTokensAcrossExtremeHues,
		},
		{
			"material-you.scheme-tokens-high-contrast",
			CheckSchemeTokensHighContrastStronger,
		},
		{
			"material-you.schema-completeness-and-identity",
			CheckSchemaCompletenessAndIdentity,
		},
		{
			"material-you.protected-semantic-tokens-preserved",
			CheckProtectedSemanticTokensPreserved,
		},
		{
			"material-you.readability-floors-extreme-hues",
			CheckReadabilityFloorsAcrossExtremeHues,
		},
		{
			"material-you.generated-palette-high-contrast",
			CheckGeneratedPaletteHighContrastStronger,
		},
		{
			"material-you.wallpaper-quantization-empty-and-achromatic",
			CheckWallpaperQuantizationEmptyAndAchromatic,
		},
		{
			"material-you.wallpaper-quantization-chromatic-images",
			CheckWallpaperQuantizationChromaticImages,
		},
	};
}

} // namespace

int main() {
	return Test::NamedChecks::Run(Checks());
}
