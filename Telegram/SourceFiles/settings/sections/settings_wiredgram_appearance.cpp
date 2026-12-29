/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_appearance.h"

#include "boxes/abstract_box.h"
#include "core/application.h"
#include "lang/lang_keys.h"
#include "settings/sections/settings_chat.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/sections/settings_wiredgram_icon_packs.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/effects/animations.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/style/style_core.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/color_editor.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_material_you_controller.h"
#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"
#include "wiredgram/wiredgram_os_appearance.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtGui/QColor>

#include <rpl/filter.h>
#include <rpl/map.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

namespace Settings {
namespace {

using namespace Builder;
using namespace WiredGram::MaterialYou;

constexpr auto kCustomWheelDots = 7;

[[nodiscard]] QColor ColorFromArgb(Argb argb) {
	return QColor(
		int((argb >> 16) & 0xFFU),
		int((argb >> 8) & 0xFFU),
		int(argb & 0xFFU));
}

[[nodiscard]] QString FormatActiveSeedStatus(const ResolvedSeed &seed) {
	return seed.statusLabel
		+ u" ("_q
		+ FormatSeedHex(seed.seedArgb)
		+ u")"_q;
}

void PaintCustomWheelSwatch(QPainter &p, int size) {
	p.setPen(Qt::NoPen);
	const auto smallSize = size / 8.;
	const auto drawDot = [&](QPointF center, int index) {
		const auto where = QPointF{
			size * (1. + center.x()) / 2.,
			size * (1. + center.y()) / 2.,
		};
		p.setBrush(ColorFromArgb(kPresetSeeds[index]));
		p.drawEllipse(
			where.x() - smallSize,
			where.y() - smallSize,
			2. * smallSize,
			2. * smallSize);
	};
	drawDot(QPointF(), 0);
	for (auto i = 0; i != (kCustomWheelDots - 1); ++i) {
		const auto angle = i * std::numbers::pi / 3.;
		const auto point = QPointF{ std::cos(angle), std::sin(angle) };
		const auto adjusted = point * (1. - (2. * smallSize / size));
		drawDot(adjusted, i + 1);
	}
}

void OpenCustomSeedEditor(Window::SessionController *controller) {
	const auto current = ColorFromArgb(
		Core::App().materialYou().settings().customSeedArgb());
	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		const auto editor = box->addRow(object_ptr<ColorEditor>(
			box,
			ColorEditor::Mode::HSL,
			current));

		const auto save = [=] {
			const auto picked = editor->color();
			if (picked.isValid()) {
				const auto argb = ArgbFromRgbaBytes(
					uint8(picked.red()),
					uint8(picked.green()),
					uint8(picked.blue()),
					255);
				if (argb) {
					Core::App().materialYou().setCustomSeedArgb(*argb);
				}
			}
			box->closeBox();
		};
		editor->submitRequests(
		) | rpl::on_next(save, editor->lifetime());

		box->setFocusCallback([=] {
			editor->setInnerFocus();
		});
		box->addButton(tr::lng_settings_save(), save);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		box->setTitle(
			tr::lng_settings_wiredgram_material_you_custom_color_title());
		box->setWidth(editor->width());
	});
	if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

class ActiveSeedStatusRow final : public Ui::RpWidget {
public:
	ActiveSeedStatusRow(
		QWidget *parent,
		rpl::producer<ResolvedSeed> seedValue);

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	void applySeed(const ResolvedSeed &seed);

	ResolvedSeed _seed;
	not_null<Ui::FlatLabel*> _title;
	not_null<Ui::FlatLabel*> _status;

};

class MaterialYouPresetPalette final : public Ui::RpWidget {
public:
	MaterialYouPresetPalette(
		QWidget *parent,
		Window::SessionController *controller,
		rpl::producer<Argb> customSeedValue);

protected:
	int resizeGetHeight(int newWidth) override;

private:
	class SwatchButton final {
	public:
		SwatchButton(
			not_null<QWidget*> parent,
			std::optional<Argb> presetArgb,
			bool selected);

		void moveToLeft(int x, int y);
		void setSelected(bool selected);
		[[nodiscard]] rpl::producer<> clicks() const;

	private:
		void paint();

		Ui::AbstractButton _widget;
		std::optional<Argb> _presetArgb;
		Ui::Animations::Simple _selectedAnimation;
		bool _selected = false;

	};

	void updateSelection(Argb activeArgb);

	std::vector<std::unique_ptr<SwatchButton>> _buttons;

};

class WiredGramAppearance final : public Section<WiredGramAppearance> {
public:
	WiredGramAppearance(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

ActiveSeedStatusRow::ActiveSeedStatusRow(
	QWidget *parent,
	rpl::producer<ResolvedSeed> seedValue)
: RpWidget(parent)
, _title(Ui::CreateChild<Ui::FlatLabel>(
	this,
	tr::lng_settings_wiredgram_material_you_active_seed(),
	st::defaultFlatLabel))
, _status(Ui::CreateChild<Ui::FlatLabel>(
	this,
	QString(),
	st::settingsUpdateState)) {
	_title->setAttribute(Qt::WA_TransparentForMouseEvents);
	_status->setAttribute(Qt::WA_TransparentForMouseEvents);

	std::move(
		seedValue
	) | rpl::on_next([=](const ResolvedSeed &seed) {
		applySeed(seed);
	}, lifetime());

	style::PaletteChanged(
	) | rpl::on_next([=] {
		update();
	}, lifetime());
}

void ActiveSeedStatusRow::applySeed(const ResolvedSeed &seed) {
	_seed = seed;
	_status->setText(FormatActiveSeedStatus(seed));
	if (width() > 0) {
		resizeToWidth(width());
	}
	update();
}

void ActiveSeedStatusRow::paintEvent(QPaintEvent *) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto size = st::settingsAccentColorSize;
	const auto x = st::settingsButtonNoIcon.padding.left();
	const auto y = (height() - size) / 2;
	const auto rect = QRectF(x, y, size, size);
	p.setBrush(ColorFromArgb(_seed.seedArgb));
	auto pen = QPen(st::shadowFg->c);
	pen.setWidthF(1.);
	p.setPen(pen);
	p.drawEllipse(rect.marginsRemoved(QMarginsF(0.5, 0.5, 0.5, 0.5)));
}

int ActiveSeedStatusRow::resizeGetHeight(int newWidth) {
	const auto padding = st::settingsButtonNoIcon.padding;
	const auto swatchSize = st::settingsAccentColorSize;
	const auto textLeft = padding.left()
		+ swatchSize
		+ st::defaultVerticalListSkip * 2;
	const auto textWidth = std::max(newWidth - textLeft - padding.right(), 1);
	_title->resizeToWidth(textWidth);
	_status->resizeToWidth(textWidth);

	const auto textHeight = _title->height() + _status->height();
	const auto contentHeight = std::max(swatchSize, textHeight);
	const auto totalHeight = padding.top() + contentHeight + padding.bottom();
	const auto textTop = (totalHeight - textHeight) / 2;
	_title->moveToLeft(textLeft, textTop, newWidth);
	_status->moveToLeft(textLeft, textTop + _title->height(), newWidth);
	return totalHeight;
}

MaterialYouPresetPalette::SwatchButton::SwatchButton(
	not_null<QWidget*> parent,
	std::optional<Argb> presetArgb,
	bool selected)
: _widget(parent.get())
, _presetArgb(presetArgb)
, _selected(selected) {
	_widget.show();
	_widget.setIsListItem(true);
	_widget.resize(st::settingsAccentColorSize, st::settingsAccentColorSize);
	_widget.paintRequest(
	) | rpl::on_next([=] {
		paint();
	}, _widget.lifetime());
}

void MaterialYouPresetPalette::SwatchButton::moveToLeft(int x, int y) {
	_widget.moveToLeft(x, y);
}

void MaterialYouPresetPalette::SwatchButton::setSelected(bool selected) {
	if (_selected == selected) {
		return;
	}
	_selected = selected;
	_selectedAnimation.start(
		[=] { _widget.update(); },
		_selected ? 0. : 1.,
		_selected ? 1. : 0.,
		st::defaultRadio.duration * 2);
}

rpl::producer<> MaterialYouPresetPalette::SwatchButton::clicks() const {
	return _widget.clicks() | rpl::to_empty;
}

void MaterialYouPresetPalette::SwatchButton::paint() {
	auto p = QPainter(&_widget);
	auto hq = PainterHighQualityEnabler(p);
	if (_presetArgb) {
		PaintRoundColorButton(
			p,
			st::settingsAccentColorSize,
			ColorFromArgb(*_presetArgb),
			_selectedAnimation.value(_selected ? 1. : 0.));
	} else {
		PaintCustomWheelSwatch(p, st::settingsAccentColorSize);
	}
}

MaterialYouPresetPalette::MaterialYouPresetPalette(
	QWidget *parent,
	Window::SessionController *controller,
	rpl::producer<Argb> customSeedValue)
: RpWidget(parent) {
	const auto initial = NormalizeOpaqueArgb(
		Core::App().materialYou().settings().customSeedArgb());
	_buttons.reserve(kPresetSeeds.size() + 1);
	for (const auto preset : kPresetSeeds) {
		auto button = std::make_unique<SwatchButton>(
			this,
			preset,
			(preset == initial));
		button->clicks(
		) | rpl::on_next([=] {
			Core::App().materialYou().setCustomSeedArgb(preset);
		}, lifetime());
		_buttons.push_back(std::move(button));
	}

	auto customButton = std::make_unique<SwatchButton>(
		this,
		std::nullopt,
		false);
	customButton->clicks(
	) | rpl::on_next([=] {
		OpenCustomSeedEditor(controller);
	}, lifetime());
	_buttons.push_back(std::move(customButton));

	std::move(
		customSeedValue
	) | rpl::on_next([=](Argb argb) {
		updateSelection(argb);
	}, lifetime());
}

void MaterialYouPresetPalette::updateSelection(Argb activeArgb) {
	const auto normalized = NormalizeOpaqueArgb(activeArgb);
	for (auto i = std::size_t(0); i != kPresetSeeds.size(); ++i) {
		_buttons[i]->setSelected(kPresetSeeds[i] == normalized);
	}
}

int MaterialYouPresetPalette::resizeGetHeight(int newWidth) {
	const auto count = int(_buttons.size());
	const auto size = st::settingsAccentColorSize;
	const auto padding = st::settingsButtonNoIcon.padding;
	const auto y = st::defaultVerticalListSkip * 2;
	if (count >= 2) {
		const auto available = newWidth - padding.left() - padding.right();
		const auto skip = (available > size * count)
			? ((available - size * count) / float64(count - 1))
			: 0.;
		auto x = float64(padding.left());
		for (const auto &button : _buttons) {
			button->moveToLeft(int(std::lround(x)), y);
			x += size + skip;
		}
	}
	return y + size + st::defaultVerticalListSkip;
}

void BuildMaterialYouSection(SectionBuilder &builder) {
	auto &materialYou = Core::App().materialYou();
	const auto sessionController = builder.controller();

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/appearance/material_you"_q,
		.title = tr::lng_settings_wiredgram_material_you(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"theme"_q,
			u"palette"_q,
			u"accent"_q,
			u"colors"_q,
		},
	});

	const auto toggle = builder.addButton({
		.id = u"wiredgram/appearance/material_you/enabled"_q,
		.title = tr::lng_settings_wiredgram_material_you_enable(),
		.icon = { &st::menuIconPalette },
		.toggled = materialYou.settings().enabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"dynamic"_q,
			u"theme"_q,
			u"palette"_q,
			u"enable"_q,
		},
	});
	if (toggle) {
		toggle->toggledChanges(
		) | rpl::filter([](bool checked) {
			return checked != Core::App().materialYou().enabled();
		}) | rpl::on_next([](bool checked) {
			Core::App().materialYou().setEnabled(checked);
		}, toggle->lifetime());
	}

	builder.addControl({
		.factory = [](not_null<Ui::VerticalLayout*> container)
		-> object_ptr<Ui::RpWidget> {
			return object_ptr<ActiveSeedStatusRow>(
				container,
				Core::App().materialYou().activeSeedValue());
		},
		.id = u"wiredgram/appearance/material_you/active_seed"_q,
		.title = tr::lng_settings_wiredgram_material_you_active_seed(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"active seed"_q,
			u"seed"_q,
			u"status"_q,
			u"swatch"_q,
			u"fallback"_q,
		},
	});

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/appearance/material_you/source"_q,
		.title = tr::lng_settings_wiredgram_material_you_source(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"seed source"_q,
			u"system accent"_q,
			u"desktop wallpaper"_q,
			u"custom color"_q,
		},
	});
	builder.addSkip(st::settingsSendTypeSkip);

	builder.addControl({
		.factory = [](not_null<Ui::VerticalLayout*> container)
		-> object_ptr<Ui::RpWidget> {
			auto wrap = object_ptr<Ui::VerticalLayout>(container);
			const auto inner = wrap.data();
			const auto group = std::make_shared<Ui::RadioenumGroup<SeedSource>>(
				Core::App().materialYou().settings().source());

			const auto addRadio = [&](SeedSource value, const QString &label) {
				inner->add(
					object_ptr<Ui::Radioenum<SeedSource>>(
						inner,
						group,
						value,
						label,
						st::settingsSendType),
					st::settingsSendTypePadding);
			};
			addRadio(
				SeedSource::SystemAccent,
				tr::lng_settings_wiredgram_material_you_source_system(tr::now));
			addRadio(
				SeedSource::DesktopWallpaper,
				tr::lng_settings_wiredgram_material_you_source_wallpaper(
					tr::now));
			addRadio(
				SeedSource::CustomColor,
				tr::lng_settings_wiredgram_material_you_source_custom(tr::now));

			group->setChangedCallback([](SeedSource value) {
				Core::App().materialYou().setSource(value);
			});
			Core::App().materialYou().settings().sourceValue(
			) | rpl::on_next([group](SeedSource value) {
				group->setValue(value);
			}, inner->lifetime());

			return object_ptr<Ui::RpWidget>(std::move(wrap));
		},
		.id = u"wiredgram/appearance/material_you/source_selector"_q,
		.title = tr::lng_settings_wiredgram_material_you_source(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"seed"_q,
			u"source"_q,
			u"system accent"_q,
			u"desktop wallpaper"_q,
			u"wallpaper"_q,
			u"custom color"_q,
		},
	});

	auto wallpaperModeShown = materialYou.settings().sourceValue(
	) | rpl::map([](SeedSource source) {
		return source == SeedSource::DesktopWallpaper;
	});
	builder.scope([&] {
		builder.addButton({
			.id = u"wiredgram/appearance/material_you/refresh_wallpaper"_q,
			.title = tr::lng_settings_wiredgram_material_you_refresh_wallpaper(),
			.st = &st::settingsButtonNoIcon,
			.onClick = [] {
				Core::App().materialYou().refreshFromWallpaper();
			},
			.keywords = {
				u"wiredgram"_q,
				u"material you"_q,
				u"wallpaper"_q,
				u"desktop wallpaper"_q,
				u"refresh"_q,
				u"extract"_q,
				u"seed"_q,
			},
		});
	}, std::move(wallpaperModeShown));

	auto customModeShown = materialYou.settings().sourceValue(
	) | rpl::map([](SeedSource source) {
		return source == SeedSource::CustomColor;
	});
	builder.scope([&] {
		builder.addControl({
			.factory = [sessionController](
					not_null<Ui::VerticalLayout*> container)
			-> object_ptr<Ui::RpWidget> {
				return object_ptr<MaterialYouPresetPalette>(
					container,
					sessionController,
					Core::App().materialYou().settings().customSeedArgbValue());
			},
			.id = u"wiredgram/appearance/material_you/presets"_q,
			.title = tr::lng_settings_wiredgram_material_you_presets(),
			.keywords = {
				u"wiredgram"_q,
				u"material you"_q,
				u"presets"_q,
				u"swatches"_q,
				u"custom color"_q,
				u"66c28b"_q,
			},
		});

		builder.addButton({
			.id = u"wiredgram/appearance/material_you/custom_color"_q,
			.title = tr::lng_settings_wiredgram_material_you_custom_color(),
			.st = &st::settingsButtonNoIcon,
			.label = materialYou.settings().customSeedArgbValue(
			) | rpl::map([](Argb argb) {
				return FormatSeedHex(argb);
			}),
			.onClick = [sessionController] {
				OpenCustomSeedEditor(sessionController);
			},
			.keywords = {
				u"wiredgram"_q,
				u"material you"_q,
				u"custom color"_q,
				u"color editor"_q,
				u"color picker"_q,
				u"seed"_q,
				u"hex"_q,
			},
		});
	}, std::move(customModeShown));

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_material_you_about());
}

void BuildIconPackSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSectionButton({
		.title = tr::lng_settings_wiredgram_icon_packs(),
		.targetSection = WiredGramIconPacksId(),
		.icon = { &st::menuIconCustomize },
		.keywords = {
			u"wiredgram"_q,
			u"icon pack"_q,
			u"icon packs"_q,
			u"icons"_q,
			u"solar"_q,
			u"lottie"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_icon_pack_about());
}

void BuildWiredGramAppearanceSectionContent(SectionBuilder &builder) {
	BuildMaterialYouSection(builder);
	BuildIconPackSection(builder);
}

const auto kMeta = BuildHelper({
	.id = WiredGramAppearance::Id(),
	.parentId = WiredGramId(),
	.title = &tr::lng_settings_wiredgram_appearance,
	.icon = &st::menuIconPalette,
}, BuildWiredGramAppearanceSectionContent);

const SectionBuildMethod kWiredGramAppearanceSection = kMeta.build;

WiredGramAppearance::WiredGramAppearance(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGramAppearance::title() {
	return tr::lng_settings_wiredgram_appearance();
}

void WiredGramAppearance::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramAppearanceSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramAppearanceId() {
	return WiredGramAppearance::Id();
}

} // namespace Settings
