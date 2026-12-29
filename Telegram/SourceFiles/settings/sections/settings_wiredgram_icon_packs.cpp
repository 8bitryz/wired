/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_icon_packs.h"

#include "base/algorithm.h"
#include "base/unique_qptr.h"
#include "base/weak_ptr.h"
#include "boxes/wiredgram_icon_pack_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "settings/sections/settings_wiredgram_appearance.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core.h"
#include "ui/text/text.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/shadow.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/wrap/vertical_layout_reorder.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_icon_pack_manager.h"
#include "wiredgram/wiredgram_icon_pack_preview.h"

#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QRectF>
#include <QtGui/QCursor>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace Settings {
namespace {

using namespace Builder;
using namespace WiredGram::IconPacks;

constexpr auto kRowVerticalPadBase = 10;
constexpr auto kGripRightGapBase = 14;
constexpr auto kSubtitleGapBase = 2;
constexpr auto kPreviewTopGapBase = 6;
constexpr auto kPreviewChipSizeBase = 24;
constexpr auto kPreviewChipGapBase = 6;
constexpr auto kPreviewChipRadiusBase = 6;
constexpr auto kBadgeGapBase = 6;
constexpr auto kBadgePadXBase = 6;
constexpr auto kBadgePadYBase = 1;
constexpr auto kToggleExtraHitBase = 12;
constexpr auto kControlsGapBase = 4;

class ToggleButton final : public Ui::AbstractButton {
public:
	ToggleButton(
		QWidget *parent,
		bool checked,
		Fn<void(bool)> onToggle);

	void setChecked(bool checked, anim::type animated = anim::type::normal);

protected:
	void paintEvent(QPaintEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;

private:
	Ui::ToggleView _toggle;

};

ToggleButton::ToggleButton(
	QWidget *parent,
	bool checked,
	Fn<void(bool)> onToggle)
: AbstractButton(parent)
, _toggle(
	st::settingsButton.toggle,
	checked,
	[=] { update(); }) {
	setPointerCursor(true);
	const auto size = _toggle.getSize();
	resize(
		size.width() + style::ConvertScale(kToggleExtraHitBase),
		size.height() + style::ConvertScale(kToggleExtraHitBase));
	addClickHandler([=, cb = std::move(onToggle)](Qt::MouseButton button) {
		if (button == Qt::LeftButton && cb) {
			cb(!_toggle.checked());
		}
	});
}

void ToggleButton::setChecked(bool checked, anim::type animated) {
	if (_toggle.checked() != checked) {
		_toggle.setChecked(checked, animated);
	}
}

void ToggleButton::onStateChanged(State was, StateChangeSource source) {
	AbstractButton::onStateChanged(was, source);
	_toggle.setStyle(isOver()
		? st::settingsButton.toggleOver
		: st::settingsButton.toggle);
	update();
}

void ToggleButton::paintEvent(QPaintEvent *) {
	auto p = Painter(this);
	const auto toggleSize = _toggle.getSize();
	const auto x = (width() - toggleSize.width()) / 2;
	const auto y = (height() - toggleSize.height()) / 2;
	_toggle.paint(p, x, y, width());
}

class IconPackRow final : public Ui::RippleButton {
public:
	IconPackRow(
		QWidget *parent,
		const PackListRow &row,
		std::vector<PreviewIconSample> previewSamples,
		Fn<void(bool)> onToggle,
		Fn<void()> onPreview,
		Fn<void(not_null<Ui::RpWidget*>, std::optional<QPoint>)> onMenu);

	[[nodiscard]] const QString &packId() const {
		return _row.packId;
	}
	void setEnabledState(bool enabled);

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	void rebuildTinted();

	PackListRow _row;
	Ui::Text::String _title;
	Ui::Text::String _subtitle;
	QString _bundledBadge;
	std::vector<PreviewIconSample> _samples;
	std::vector<QImage> _tinted;
	not_null<ToggleButton*> _toggleButton;
	not_null<Ui::IconButton*> _menuButton;

};

IconPackRow::IconPackRow(
	QWidget *parent,
	const PackListRow &row,
	std::vector<PreviewIconSample> previewSamples,
	Fn<void(bool)> onToggle,
	Fn<void()> onPreview,
	Fn<void(not_null<Ui::RpWidget*>, std::optional<QPoint>)> onMenu)
: RippleButton(parent, st::defaultRippleAnimation)
, _row(row)
, _title(st::semiboldTextStyle, row.title)
, _subtitle(st::defaultTextStyle, row.subtitle)
, _bundledBadge(row.capabilities.showBundledBadge
	? tr::lng_settings_wiredgram_icon_packs_bundled(tr::now)
	: QString())
, _samples(std::move(previewSamples))
, _toggleButton(Ui::CreateChild<ToggleButton>(
	this,
	row.enabled,
	std::move(onToggle)))
, _menuButton(Ui::CreateChild<Ui::IconButton>(
	this,
	st::themesMenuToggle)) {
	setAcceptBoth(true);
	setIsListItem(true);

	_menuButton->setIsMenuButton(true);
	_menuButton->setAccessibleName(
		tr::lng_profile_action_short_more(tr::now));
	_menuButton->setClickedCallback([=, menuBtn = _menuButton] {
		if (onMenu) {
			onMenu(menuBtn, std::nullopt);
		}
	});

	addClickHandler([=](Qt::MouseButton which) {
		if (which == Qt::RightButton) {
			if (onMenu) {
				onMenu(this, QCursor::pos());
			}
		} else if (which == Qt::LeftButton && onPreview) {
			onPreview();
		}
	});

	rebuildTinted();
	style::PaletteChanged(
	) | rpl::on_next([=] {
		rebuildTinted();
		update();
	}, lifetime());
}

void IconPackRow::setEnabledState(bool enabled) {
	_row.enabled = enabled;
	_toggleButton->setChecked(enabled, anim::type::normal);
}

void IconPackRow::rebuildTinted() {
	_tinted.clear();
	_tinted.reserve(_samples.size());
	const auto tint = st::menuIconFg->c;
	for (const auto &sample : _samples) {
		_tinted.push_back(TintPreviewIconMask(sample.whiteAlphaMask, tint));
	}
}

int IconPackRow::resizeGetHeight(int newWidth) {
	const auto padY = style::ConvertScale(kRowVerticalPadBase);
	auto contentHeight = st::semiboldFont->height;
	if (!_subtitle.isEmpty()) {
		contentHeight += style::ConvertScale(kSubtitleGapBase)
			+ st::normalFont->height;
	}
	if (!_samples.empty()) {
		contentHeight += style::ConvertScale(kPreviewTopGapBase)
			+ style::ConvertScale(kPreviewChipSizeBase);
	}
	const auto totalHeight = std::max(
		padY * 2 + contentHeight,
		_menuButton->height() + padY);

	const auto rightMargin = st::settingsButtonNoIcon.padding.right() / 2;
	_menuButton->moveToRight(
		rightMargin,
		(totalHeight - _menuButton->height()) / 2,
		newWidth);
	_toggleButton->moveToRight(
		rightMargin
			+ _menuButton->width()
			+ style::ConvertScale(kControlsGapBase),
		(totalHeight - _toggleButton->height()) / 2,
		newWidth);
	return totalHeight;
}

void IconPackRow::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto over = isOver() || isDown();
	p.fillRect(
		e->rect(),
		over ? st::settingsButton.textBgOver : st::settingsButton.textBg);
	paintRipple(p, 0, 0);

	const auto leftPad = st::settingsButtonNoIcon.padding.left();
	const auto gripWidth = st::stickersReorderIcon.width();
	const auto gripHeight = st::stickersReorderIcon.height();
	if (_row.capabilities.reorderable) {
		st::stickersReorderIcon.paint(
			p,
			leftPad,
			(height() - gripHeight) / 2,
			width());
	}

	const auto contentLeft = leftPad
		+ gripWidth
		+ style::ConvertScale(kGripRightGapBase);
	const auto rightMargin = st::settingsButtonNoIcon.padding.right() / 2;
	const auto controlsWidth = rightMargin
		+ _menuButton->width()
		+ style::ConvertScale(kControlsGapBase)
		+ _toggleButton->width()
		+ style::ConvertScale(kControlsGapBase);
	const auto contentWidth = std::max(
		1,
		width() - contentLeft - controlsWidth);

	auto y = style::ConvertScale(kRowVerticalPadBase);
	const auto titleHeight = st::semiboldFont->height;

	auto titleAvailableWidth = contentWidth;
	auto badgeWidth = 0;
	auto badgeHeight = 0;
	const auto badgeGap = style::ConvertScale(kBadgeGapBase);
	const auto badgePadX = style::ConvertScale(kBadgePadXBase);
	const auto badgePadY = style::ConvertScale(kBadgePadYBase);
	const auto badgeFont = st::settingsPremiumNewBadge.style.font;
	if (!_bundledBadge.isEmpty()) {
		badgeWidth = badgeFont->width(_bundledBadge) + badgePadX * 2;
		badgeHeight = badgeFont->height + badgePadY * 2;
		titleAvailableWidth = std::max(
			1,
			contentWidth - badgeWidth - badgeGap);
	}

	p.setPen(st::windowBoldFg);
	_title.drawLeftElided(
		p,
		contentLeft,
		y,
		titleAvailableWidth,
		width());

	if (!_bundledBadge.isEmpty() && badgeWidth > 0) {
		const auto drawnTitleWidth = std::min(
			_title.maxWidth(),
			titleAvailableWidth);
		const auto badgeX = contentLeft + drawnTitleWidth + badgeGap;
		const auto badgeY = y + (titleHeight - badgeHeight) / 2;
		if (badgeX + badgeWidth <= contentLeft + contentWidth) {
			const auto badgeRect = style::rtlrect(
				badgeX,
				badgeY,
				badgeWidth,
				badgeHeight,
				width());
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st::activeButtonBg);
			p.drawRoundedRect(
				QRectF(badgeRect),
				badgeHeight / 2.,
				badgeHeight / 2.);
			p.setFont(badgeFont);
			p.setPen(st::windowFgActive);
			p.drawText(
				badgeRect,
				Qt::AlignCenter,
				_bundledBadge);
		}
	}

	y += titleHeight;
	if (!_subtitle.isEmpty()) {
		y += style::ConvertScale(kSubtitleGapBase);
		p.setPen(st::windowSubTextFg);
		_subtitle.drawLeftElided(
			p,
			contentLeft,
			y,
			contentWidth,
			width());
		y += st::normalFont->height;
	}

	if (!_tinted.empty()) {
		y += style::ConvertScale(kPreviewTopGapBase);
		const auto chipSize = style::ConvertScale(kPreviewChipSizeBase);
		const auto chipGap = style::ConvertScale(kPreviewChipGapBase);
		const auto chipRadius = style::ConvertScale(kPreviewChipRadiusBase);
		auto hq = PainterHighQualityEnabler(p);
		auto x = contentLeft;
		for (const auto &tinted : _tinted) {
			if (x + chipSize > contentLeft + contentWidth) {
				break;
			}
			const auto chipRect = style::rtlrect(
				x,
				y,
				chipSize,
				chipSize,
				width());
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(
				chipRect,
				chipRadius,
				chipRadius);
			if (!tinted.isNull()) {
				const auto dpr = std::max(1., tinted.devicePixelRatio());
				const auto drawW = tinted.width() / dpr;
				const auto drawH = tinted.height() / dpr;
				const auto target = QRectF(
					chipRect.x() + (chipSize - drawW) * 0.5,
					chipRect.y() + (chipSize - drawH) * 0.5,
					drawW,
					drawH);
				p.drawImage(target, tinted);
			}
			x += chipSize + chipGap;
		}
	}
}

class DefaultFallbackRow final : public Ui::RpWidget {
public:
	DefaultFallbackRow(
		QWidget *parent,
		const PackListRow &row);

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	Ui::Text::String _title;
	Ui::Text::String _subtitle;
	Ui::ToggleView _lockedToggle;

};

DefaultFallbackRow::DefaultFallbackRow(
	QWidget *parent,
	const PackListRow &row)
: RpWidget(parent)
, _title(st::semiboldTextStyle, row.title)
, _subtitle(st::defaultTextStyle, row.subtitle)
, _lockedToggle(
	st::settingsButtonNoIconLocked.toggle,
	true,
	[=] { update(); }) {
	_lockedToggle.setLocked(true);
	style::PaletteChanged(
	) | rpl::on_next([=] {
		update();
	}, lifetime());
}

int DefaultFallbackRow::resizeGetHeight(int) {
	const auto padY = style::ConvertScale(kRowVerticalPadBase);
	auto contentHeight = st::semiboldFont->height;
	if (!_subtitle.isEmpty()) {
		contentHeight += style::ConvertScale(kSubtitleGapBase)
			+ st::normalFont->height;
	}
	return std::max(
		padY * 2 + contentHeight,
		st::themesMenuToggle.height + padY);
}

void DefaultFallbackRow::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	p.fillRect(e->rect(), st::settingsButton.textBg);

	const auto leftPad = st::settingsButtonNoIcon.padding.left();
	const auto gripWidth = st::stickersReorderIcon.width();
	const auto lockSize = st::menuIconLock.size();
	st::menuIconLock.paint(
		p,
		leftPad + (gripWidth - lockSize.width()) / 2,
		(height() - lockSize.height()) / 2,
		width());

	const auto rightMargin = st::settingsButtonNoIcon.padding.right() / 2;
	const auto toggleSize = _lockedToggle.getSize();
	const auto toggleHitW = toggleSize.width()
		+ style::ConvertScale(kToggleExtraHitBase);
	const auto toggleAreaRight = width()
		- rightMargin
		- st::themesMenuToggle.width
		- style::ConvertScale(kControlsGapBase);
	const auto toggleLeft = toggleAreaRight
		- toggleHitW
		+ (toggleHitW - toggleSize.width()) / 2;
	const auto toggleTop = (height() - toggleSize.height()) / 2;
	_lockedToggle.paint(p, toggleLeft, toggleTop, width());

	const auto contentLeft = leftPad
		+ gripWidth
		+ style::ConvertScale(kGripRightGapBase);
	const auto contentWidth = std::max(
		1,
		toggleAreaRight - toggleHitW - style::ConvertScale(kControlsGapBase)
			- contentLeft);

	auto y = style::ConvertScale(kRowVerticalPadBase);
	p.setPen(st::windowBoldFg);
	_title.drawLeftElided(p, contentLeft, y, contentWidth, width());
	if (!_subtitle.isEmpty()) {
		y += st::semiboldFont->height + style::ConvertScale(kSubtitleGapBase);
		p.setPen(st::windowSubTextFg);
		_subtitle.drawLeftElided(p, contentLeft, y, contentWidth, width());
	}
}

class IconPackListWidget final : public Ui::RpWidget {
public:
	IconPackListWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

protected:
	int resizeGetHeight(int newWidth) override;

private:
	void syncFromManager();
	void scheduleRebuild();
	void rebuild();
	void showRowMenu(
		not_null<Ui::RpWidget*> anchor,
		const QString &packId,
		std::optional<QPoint> cursor);
	void openPreview(const QString &packId);
	void exportPack(const QString &packId);
	void confirmDeletePack(const QString &packId);

	const not_null<Window::SessionController*> _controller;
	const not_null<Ui::VerticalLayout*> _outer;
	const not_null<Ui::VerticalLayout*> _reorderableRows;
	const not_null<Ui::VerticalLayout*> _fallbackContainer;
	std::unique_ptr<Ui::VerticalLayoutReorder> _reorder;
	base::unique_qptr<Ui::PopupMenu> _menu;
	rpl::lifetime _reorderLifetime;
	std::vector<QString> _packIds;
	std::vector<const IconPackArchive*> _packArchives;
	std::vector<IconPackRow*> _rowWidgets;
	bool _dragging = false;
	bool _suppressSync = false;
	bool _rebuildScheduled = false;
	bool _pendingRebuildAfterDrag = false;

};

IconPackListWidget::IconPackListWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _outer(Ui::CreateChild<Ui::VerticalLayout>(this))
, _reorderableRows(_outer->add(object_ptr<Ui::VerticalLayout>(_outer.get())))
, _fallbackContainer(
	_outer->add(object_ptr<Ui::VerticalLayout>(_outer.get()))) {
	rebuild();

	Core::App().iconPacks().changes(
	) | rpl::on_next([=] {
		if (!_suppressSync) {
			syncFromManager();
		}
	}, lifetime());

	_outer->heightValue(
	) | rpl::on_next([=](int h) {
		resize(width(), h);
	}, lifetime());
}

int IconPackListWidget::resizeGetHeight(int newWidth) {
	_outer->resizeToWidth(newWidth);
	return _outer->heightNoMargins();
}

void IconPackListWidget::syncFromManager() {
	if (_dragging) {
		_pendingRebuildAfterDrag = true;
		return;
	}
	const auto &manager = Core::App().iconPacks();
	const auto summaries = manager.packs();
	if (summaries.size() == _packIds.size()
		&& _packArchives.size() == summaries.size()
		&& _rowWidgets.size() == summaries.size()) {
		auto sameStructure = true;
		for (auto i = std::size_t(0); i != summaries.size(); ++i) {
			const auto archive = manager.packArchive(
				summaries[i].metadata.packId);
			if (summaries[i].metadata.packId != _packIds[i]
				|| archive.get() != _packArchives[i]) {
				sameStructure = false;
				break;
			}
		}
		if (sameStructure) {
			for (auto i = std::size_t(0); i != summaries.size(); ++i) {
				_rowWidgets[i]->setEnabledState(summaries[i].enabled);
			}
			return;
		}
	}
	scheduleRebuild();
}

void IconPackListWidget::scheduleRebuild() {
	if (_dragging) {
		_pendingRebuildAfterDrag = true;
		return;
	}
	if (_rebuildScheduled) {
		return;
	}
	_rebuildScheduled = true;
	Ui::PostponeCall(crl::guard(this, [=] {
		_rebuildScheduled = false;
		if (_dragging) {
			_pendingRebuildAfterDrag = true;
		} else {
			rebuild();
		}
	}));
}

void IconPackListWidget::rebuild() {
	_menu = nullptr;
	_reorderLifetime.destroy();
	_reorder = nullptr;
	_reorderableRows->clear();
	_fallbackContainer->clear();
	_packIds.clear();
	_packArchives.clear();
	_rowWidgets.clear();
	_pendingRebuildAfterDrag = false;

	auto &manager = Core::App().iconPacks();
	const auto rows = BuildPackListRows(
		manager,
		tr::lng_settings_wiredgram_icon_packs_default_title(tr::now),
		tr::lng_settings_wiredgram_icon_packs_default_subtitle(tr::now));
	const auto iconPx = style::ConvertScale(kRowPreviewIconPx);
	const auto dpr = std::max(1, style::DevicePixelRatio());

	for (const auto &row : rows) {
		if (row.isDefaultFallback) {
			_fallbackContainer->add(object_ptr<DefaultFallbackRow>(
				_fallbackContainer.get(),
				row));
			continue;
		}
		auto samples = std::vector<PreviewIconSample>();
		const auto archive = manager.packArchive(row.packId);
		if (archive) {
			samples = RenderRowPreviewStripMasks(
				*archive,
				kRowPreviewStripCount,
				iconPx,
				dpr);
		}
		const auto packId = row.packId;
		const auto widget = _reorderableRows->add(object_ptr<IconPackRow>(
			_reorderableRows.get(),
			row,
			std::move(samples),
			[packId](bool nextEnabled) {
				Core::App().iconPacks().setPackEnabled(packId, nextEnabled);
			},
			[=, packId = packId] {
				if (!_dragging) {
					openPreview(packId);
				}
			},
			[=, packId = packId](
					not_null<Ui::RpWidget*> anchor,
					std::optional<QPoint> cursor) {
				showRowMenu(anchor, packId, cursor);
			}));
		_packIds.push_back(packId);
		_packArchives.push_back(archive.get());
		_rowWidgets.push_back(widget);
	}

	if (_packIds.size() > 1) {
		_reorder = std::make_unique<Ui::VerticalLayoutReorder>(
			_reorderableRows);
		_reorder->updates(
		) | rpl::on_next([=](Ui::VerticalLayoutReorder::Single update) {
			using State = Ui::VerticalLayoutReorder::State;
			if (update.state == State::Started) {
				_dragging = true;
			} else if (_dragging) {
				if (update.state == State::Applied) {
					const auto from = update.oldPosition;
					const auto to = update.newPosition;
					_suppressSync = true;
					const auto applied = ApplyPackListDragReorder(
						Core::App().iconPacks(),
						from,
						to);
					_suppressSync = false;
					if (applied
						&& from >= 0
						&& to >= 0
						&& from < int(_packIds.size())
						&& to < int(_packIds.size())) {
						base::reorder(_packIds, from, to);
						base::reorder(_packArchives, from, to);
						base::reorder(_rowWidgets, from, to);
					} else {
						_pendingRebuildAfterDrag = true;
					}
				}
				Ui::PostponeCall(crl::guard(this, [=] {
					_dragging = false;
					if (_pendingRebuildAfterDrag) {
						_pendingRebuildAfterDrag = false;
						rebuild();
					}
				}));
			}
		}, _reorderLifetime);
		_reorder->start();
	}

	if (width() > 0) {
		_outer->resizeToWidth(width());
	}
}

void IconPackListWidget::showRowMenu(
		not_null<Ui::RpWidget*> anchor,
		const QString &packId,
		std::optional<QPoint> cursor) {
	const auto summary = Core::App().iconPacks().packSummary(packId);
	if (!summary) {
		return;
	}
	const auto caps = PackCapabilitiesFor(*summary);
	_menu = base::make_unique_q<Ui::PopupMenu>(
		anchor,
		st::popupMenuWithIcons);
	const auto menu = _menu.get();
	auto addAction = Ui::Menu::CreateAddActionCallback(menu);
	if (caps.canPreview) {
		addAction({
			.text = tr::lng_settings_wiredgram_icon_packs_preview(tr::now),
			.handler = crl::guard(this, [=] { openPreview(packId); }),
			.icon = &st::menuIconInfo,
		});
	}
	if (caps.canExport) {
		addAction({
			.text = tr::lng_settings_wiredgram_icon_packs_export(tr::now),
			.handler = crl::guard(this, [=] { exportPack(packId); }),
			.icon = &st::menuIconExportTheme,
		});
	}
	if (caps.canDelete) {
		addAction({
			.text = tr::lng_settings_wiredgram_icon_packs_delete(tr::now),
			.handler = crl::guard(this, [=] { confirmDeletePack(packId); }),
			.icon = &st::menuIconDeleteAttention,
			.isAttention = true,
		});
	}
	if (menu->empty()) {
		_menu = nullptr;
		return;
	}
	if (cursor) {
		menu->popup(*cursor);
	} else {
		const auto extend = Ui::BoxShadow::ExtendFor(menu->st().shadow);
		const auto corner = QPoint(
			anchor->width() + extend.right(),
			anchor->height());
		using Origin = Ui::PanelAnimation::Origin;
		menu->setForcedOrigin(style::RightToLeft()
			? Origin::TopLeft
			: Origin::TopRight);
		const auto position = Ui::PopupMenu::ConstrainToParentScreen(
			menu,
			anchor->mapToGlobal(corner));
		menu->popup(position);
	}
}

void IconPackListWidget::openPreview(const QString &packId) {
	const auto archive = Core::App().iconPacks().packArchive(packId);
	if (!archive) {
		return;
	}
	ShowPreviewIconPackBox(
		_controller->uiShow(),
		_controller.get(),
		*archive);
}

void IconPackListWidget::exportPack(const QString &packId) {
	const auto summary = Core::App().iconPacks().packSummary(packId);
	if (!summary) {
		return;
	}
	const auto packName = summary->metadata.packName;
	const auto suggested = SuggestedExportFileName(*summary);
	const auto show = _controller->uiShow();
	FileDialog::GetWritePath(
		Core::App().getFileDialogParent(),
		tr::lng_settings_wiredgram_icon_packs_export_title(tr::now),
		tr::lng_settings_wiredgram_icon_packs_file_filter(tr::now),
		suggested,
		crl::guard(_controller, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			if (!path.endsWith(u".icons"_q, Qt::CaseInsensitive)) {
				path += u".icons"_q;
			}
			auto error = QString();
			if (Core::App().iconPacks().exportPack(packId, path, &error)) {
				if (show && show->valid()) {
					show->showToast(
						tr::lng_settings_wiredgram_icon_packs_exported_toast(
							tr::now,
							lt_name,
							packName));
				}
			} else {
				ShowIconPackErrorBox(show, IconPackErrorCode::IoError);
			}
		}));
}

void IconPackListWidget::confirmDeletePack(const QString &packId) {
	const auto summary = Core::App().iconPacks().packSummary(packId);
	if (!summary || summary->bundled) {
		return;
	}
	const auto packName = summary->metadata.packName;
	const auto show = _controller->uiShow();
	const auto submitted = std::make_shared<bool>(false);
	_controller->show(Ui::MakeConfirmBox({
		.text = tr::lng_settings_wiredgram_icon_packs_delete_sure(
			lt_name,
			rpl::single(packName)),
		.confirmed = [packId, packName, show, submitted](Fn<void()> close) {
			if (*submitted) {
				return;
			}
			*submitted = true;
			auto error = QString();
			const auto removed = Core::App().iconPacks().deletePack(
				packId,
				&error);
			close();
			if (removed) {
				if (show && show->valid()) {
					show->showToast(
						tr::lng_settings_wiredgram_icon_packs_deleted_toast(
							tr::now,
							lt_name,
							packName));
				}
			} else {
				ShowIconPackErrorBox(show, IconPackErrorCode::IoError);
			}
		},
		.confirmText = tr::lng_box_delete(),
		.confirmStyle = &st::attentionBoxButton,
		.title = tr::lng_settings_wiredgram_icon_packs_delete_title(),
	}));
}

class WiredGramIconPacks final : public Section<WiredGramIconPacks> {
public:
	WiredGramIconPacks(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

void BuildWiredGramIconPacksSectionContent(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto weakController = base::make_weak(controller);

	builder.addSkip();
	builder.addButton({
		.id = u"wiredgram/appearance/icon_packs/install"_q,
		.title = tr::lng_settings_wiredgram_icon_packs_install(),
		.icon = { &st::menuIconImportTheme },
		.onClick = [weakController] {
			const auto strongController = weakController.get();
			if (!strongController) {
				return;
			}
			const auto show = strongController->uiShow();
			FileDialog::GetOpenPath(
				Core::App().getFileDialogParent(),
				tr::lng_settings_wiredgram_icon_packs_choose_file(tr::now),
				tr::lng_settings_wiredgram_icon_packs_file_filter(tr::now),
				crl::guard(weakController, [show, weakController](
						FileDialog::OpenResult &&res) {
					if (!res.paths.isEmpty()) {
						OpenIconPackFromFile(
							show,
							weakController.get(),
							res.paths.front());
					} else if (!res.remoteContent.isEmpty()) {
						OpenIconPackFromBytes(
							show,
							weakController.get(),
							std::move(res.remoteContent));
					}
				}));
		},
		.keywords = {
			u"wiredgram"_q,
			u"icon pack"_q,
			u"icon packs"_q,
			u"icons"_q,
			u"install"_q,
			u"import"_q,
			u"file"_q,
			u".icons"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_icon_packs_stack_about());

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/appearance/icon_packs/list"_q,
		.title = tr::lng_settings_wiredgram_icon_packs_list(),
		.keywords = {
			u"wiredgram"_q,
			u"icon packs"_q,
			u"solar"_q,
			u"bundled"_q,
			u"stack"_q,
			u"reorder"_q,
			u"default"_q,
		},
	});

	builder.addControl({
		.factory = [controller](not_null<Ui::VerticalLayout*> container)
		-> object_ptr<Ui::RpWidget> {
			if (!controller) {
				return { nullptr };
			}
			return object_ptr<IconPackListWidget>(container, controller);
		},
		.id = u"wiredgram/appearance/icon_packs/packs"_q,
		.title = tr::lng_settings_wiredgram_icon_packs_list(),
		.keywords = {
			u"wiredgram"_q,
			u"icon packs"_q,
			u"solar"_q,
			u"bundled"_q,
			u"preview"_q,
			u"export"_q,
			u"delete"_q,
			u"telegram default"_q,
		},
	});

	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = WiredGramIconPacks::Id(),
	.parentId = WiredGramAppearanceId(),
	.title = &tr::lng_settings_wiredgram_icon_packs,
	.icon = &st::menuIconCustomize,
}, BuildWiredGramIconPacksSectionContent);

const SectionBuildMethod kWiredGramIconPacksSection = kMeta.build;

WiredGramIconPacks::WiredGramIconPacks(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGramIconPacks::title() {
	return tr::lng_settings_wiredgram_icon_packs();
}

void WiredGramIconPacks::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramIconPacksSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramIconPacksId() {
	return WiredGramIconPacks::Id();
}

} // namespace Settings
