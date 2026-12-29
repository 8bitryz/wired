/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "boxes/wiredgram_icon_pack_box.h"

#include "boxes/abstract_box.h"
#include "core/application.h"
#include "lang/lang_keys.h"
#include "ui/basic_click_handlers.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core.h"
#include "ui/text/text_utilities.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "window/window_session_controller_link_info.h"

#include "styles/style_layers.h"

#include <QtCore/QRectF>

#include <rpl/combine.h>
#include <rpl/map.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace WiredGram::IconPacks {
namespace {

constexpr auto kPreviewColumns = 6;
constexpr auto kPreviewTileGapBase = 8;
constexpr auto kPreviewTileSizeBase = 46;
constexpr auto kPreviewTileRadiusBase = 8;

[[nodiscard]] rpl::producer<QString> ErrorMessageForCode(
		IconPackErrorCode errorCode) {
	switch (errorCode) {
	case IconPackErrorCode::ArchiveTooLarge:
	case IconPackErrorCode::TooManyEntries:
	case IconPackErrorCode::UncompressedTooLarge:
	case IconPackErrorCode::AssetTooLarge:
		return tr::lng_wiredgram_icon_pack_error_limits();
	case IconPackErrorCode::UnsafePath:
		return tr::lng_wiredgram_icon_pack_error_unsafe_path();
	case IconPackErrorCode::MissingMetadata:
	case IconPackErrorCode::MetadataTooLarge:
	case IconPackErrorCode::InvalidMetadata:
		return tr::lng_wiredgram_icon_pack_error_metadata();
	case IconPackErrorCode::ReservedPackId:
		return tr::lng_wiredgram_icon_pack_error_reserved();
	case IconPackErrorCode::NoValidAssets:
		return tr::lng_wiredgram_icon_pack_error_no_assets();
	case IconPackErrorCode::IoError:
		return tr::lng_wiredgram_icon_pack_error_io();
	case IconPackErrorCode::EmptyInput:
	case IconPackErrorCode::InvalidArchive:
	case IconPackErrorCode::None:
		break;
	}
	return tr::lng_wiredgram_icon_pack_error_invalid();
}

void PresentBox(
		const std::shared_ptr<Ui::Show> &show,
		Window::SessionController *controller,
		object_ptr<Ui::BoxContent> box) {
	if (show && show->valid()) {
		show->showBox(std::move(box));
	} else if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

void OpenAuthorMention(
		const base::weak_ptr<Window::SessionController> &weakController,
		const QString &username) {
	if (username.isEmpty() || Core::App().passcodeLocked()) {
		return;
	}
	auto controller = weakController.get();
	if (!controller) {
		if (const auto window = Core::App().activeWindow()) {
			controller = window->sessionController();
		}
	}
	if (!controller) {
		return;
	}
	controller->showPeerByLink(Window::PeerByLinkInfo{
		.usernameOrId = username,
		.resolveType = Window::ResolveType::Mention,
	});
}

[[nodiscard]] rpl::producer<TextWithEntities> BuildAuthorMarkedText(
		const std::vector<AuthorSegment> &segments,
		std::vector<QString> &usernamesOut) {
	usernamesOut.clear();
	auto value = tr::marked();
	auto linkIndex = 1;
	for (const auto &segment : segments) {
		if (segment.isMention()) {
			value.append(tr::link(segment.text, linkIndex));
			usernamesOut.push_back(segment.username);
			++linkIndex;
		} else {
			value.append(segment.text);
		}
	}
	return tr::lng_wiredgram_icon_pack_author(
		lt_author,
		rpl::single(std::move(value)),
		tr::marked);
}

[[nodiscard]] rpl::producer<QString> FormatCountsText(
		int resolvedIcons,
		int animationOverrides) {
	return rpl::combine(
		tr::lng_wiredgram_icon_pack_icons_count(
			lt_count,
			rpl::single(float64(resolvedIcons))),
		tr::lng_wiredgram_icon_pack_animations_count(
			lt_count,
			rpl::single(float64(animationOverrides)))
	) | rpl::map([](QString iconsText, QString animationsText) {
		return iconsText + u" · "_q + animationsText;
	});
}

class IconPackPreviewGrid final : public Ui::RpWidget {
public:
	IconPackPreviewGrid(
		QWidget *parent,
		std::vector<PreviewIconSample> samples);

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	void rebuildTinted();

	std::vector<PreviewIconSample> _samples;
	std::vector<QImage> _tinted;
	int _columns = kPreviewColumns;
	int _tileSize = 0;
	int _gap = 0;

};

IconPackPreviewGrid::IconPackPreviewGrid(
	QWidget *parent,
	std::vector<PreviewIconSample> samples)
: RpWidget(parent)
, _samples(std::move(samples))
, _tileSize(style::ConvertScale(kPreviewTileSizeBase))
, _gap(style::ConvertScale(kPreviewTileGapBase)) {
	rebuildTinted();
	style::PaletteChanged(
	) | rpl::on_next([=] {
		rebuildTinted();
		update();
	}, lifetime());
}

void IconPackPreviewGrid::rebuildTinted() {
	_tinted.clear();
	_tinted.reserve(_samples.size());
	const auto tint = st::menuIconFg->c;
	for (const auto &sample : _samples) {
		_tinted.push_back(TintPreviewIconMask(sample.whiteAlphaMask, tint));
	}
}

int IconPackPreviewGrid::resizeGetHeight(int newWidth) {
	if (_samples.empty()) {
		return 0;
	}
	_gap = style::ConvertScale(kPreviewTileGapBase);
	const auto minTile = style::ConvertScale(kPreviewTileSizeBase);
	_columns = std::clamp(
		(newWidth + _gap) / std::max(1, minTile + _gap),
		1,
		kPreviewColumns);
	_tileSize = std::max(
		minTile,
		(newWidth - (_columns - 1) * _gap) / _columns);
	const auto rows = (int(_samples.size()) + _columns - 1) / _columns;
	return rows * _tileSize + std::max(0, rows - 1) * _gap;
}

void IconPackPreviewGrid::paintEvent(QPaintEvent *e) {
	if (_tinted.empty() || _columns <= 0 || _tileSize <= 0) {
		return;
	}
	auto p = Painter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto radius = style::ConvertScale(kPreviewTileRadiusBase);
	const auto count = int(_tinted.size());
	const auto totalGridWidth = std::min(count, _columns) * _tileSize
		+ std::max(0, std::min(count, _columns) - 1) * _gap;
	const auto startX = std::max(0, (width() - totalGridWidth) / 2);

	for (auto i = 0; i != count; ++i) {
		const auto row = i / _columns;
		const auto col = i % _columns;
		const auto x = startX + col * (_tileSize + _gap);
		const auto y = row * (_tileSize + _gap);
		const auto tileRect = QRect(x, y, _tileSize, _tileSize);

		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(tileRect, radius, radius);

		const auto &tinted = _tinted[i];
		if (!tinted.isNull()) {
			const auto dpr = std::max(1., tinted.devicePixelRatio());
			const auto drawW = tinted.width() / dpr;
			const auto drawH = tinted.height() / dpr;
			const auto target = QRectF(
				x + (_tileSize - drawW) * 0.5,
				y + (_tileSize - drawH) * 0.5,
				drawW,
				drawH);
			p.drawImage(target, tinted);
		}
	}
}

void PopulateIconPackBoxDetails(
		not_null<Ui::GenericBox*> box,
		const base::weak_ptr<Window::SessionController> &weakController,
		const IconPackMetadata &metadata,
		bool isUpdate,
		const QString &existingVersion,
		int resolvedIconCount,
		int lottieCount,
		std::vector<PreviewIconSample> samples) {
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(tr::bold(metadata.packName)),
			st::boxLabel),
		st::boxRowPadding);

	if (!metadata.author.isEmpty()) {
		const auto segments = ParseAuthorSegments(metadata.author);
		auto usernames = std::vector<QString>();
		auto markedAuthor = BuildAuthorMarkedText(segments, usernames);
		const auto authorLabel = box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				std::move(markedAuthor),
				st::boxDividerLabel),
			QMargins(
				st::boxRowPadding.left(),
				st::boxLittleSkip / 2,
				st::boxRowPadding.right(),
				0));
		const auto weakBox = base::make_weak(box.get());
		for (auto i = 0; i != int(usernames.size()); ++i) {
			const auto username = usernames[i];
			authorLabel->setLink(
				i + 1,
				std::make_shared<LambdaClickHandler>([=] {
					if (const auto strongBox = weakBox.get()) {
						strongBox->closeBox();
					}
					OpenAuthorMention(weakController, username);
				}));
		}
	}

	auto versionText = isUpdate
		? tr::lng_wiredgram_icon_pack_version_update(
			lt_from,
			rpl::single(existingVersion),
			lt_to,
			rpl::single(metadata.version))
		: tr::lng_wiredgram_icon_pack_version(
			lt_version,
			rpl::single(metadata.version));
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			std::move(versionText),
			st::boxDividerLabel),
		QMargins(
			st::boxRowPadding.left(),
			st::boxLittleSkip / 2,
			st::boxRowPadding.right(),
			0));

	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			FormatCountsText(resolvedIconCount, lottieCount),
			st::boxDividerLabel),
		QMargins(
			st::boxRowPadding.left(),
			st::boxLittleSkip / 2,
			st::boxRowPadding.right(),
			0));

	if (!samples.empty()) {
		box->addRow(
			object_ptr<IconPackPreviewGrid>(
				box,
				std::move(samples)),
			QMargins(
				st::boxRowPadding.left(),
				st::boxLittleSkip,
				st::boxRowPadding.right(),
				0));
	}
}

} // namespace

void ShowIconPackErrorBox(
		std::shared_ptr<Ui::Show> show,
		IconPackErrorCode errorCode) {
	auto text = ErrorMessageForCode(errorCode);
	auto box = Ui::MakeInformBox({
		.text = std::move(text),
		.title = tr::lng_wiredgram_icon_pack_error_title(),
	});
	PresentBox(show, nullptr, std::move(box));
}

void ShowInstallIconPackBox(
		std::shared_ptr<Ui::Show> show,
		Window::SessionController *controller,
		PreparedIconPackInstall prepared,
		Fn<void(const IconPackInstallResult &)> onInstalled) {
	if (!prepared.ok()) {
		ShowIconPackErrorBox(show, prepared.errorCode);
		return;
	}

	const auto metadata = prepared.archive->metadata();
	const auto isUpdate = prepared.isUpdate;
	const auto existingVersion = prepared.existingVersion;
	const auto resolvedIconCount
		= prepared.archive->resolvedDesktopIconCount();
	const auto lottieCount = prepared.archive->lottieOverrideCount();
	const auto iconPx = style::ConvertScale(kDefaultPreviewIconPx);
	const auto dpr = std::max(1, style::DevicePixelRatio());
	auto samples = std::make_shared<std::vector<PreviewIconSample>>(
		RenderPreviewGridMasks(
			*prepared.archive,
			kDefaultPreviewGridCount,
			iconPx,
			dpr));
	auto validatedBytes = std::make_shared<QByteArray>(
		std::move(prepared.validatedArchiveBytes));
	const auto weakController = base::make_weak(controller);

	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(isUpdate
			? tr::lng_wiredgram_icon_pack_update_title()
			: tr::lng_wiredgram_icon_pack_install_title());

		PopulateIconPackBoxDetails(
			box,
			weakController,
			metadata,
			isUpdate,
			existingVersion,
			resolvedIconCount,
			lottieCount,
			std::move(*samples));

		Ui::Checkbox *enableCheckbox = nullptr;
		if (!isUpdate) {
			enableCheckbox = box->addRow(
				object_ptr<Ui::Checkbox>(
					box,
					tr::lng_wiredgram_icon_pack_enable_after_install(),
					true,
					st::defaultBoxCheckbox),
				QMargins(
					st::boxRowPadding.left(),
					st::boxLittleSkip,
					st::boxRowPadding.right(),
					0));
		} else {
			box->addRow(
				object_ptr<Ui::FlatLabel>(
					box,
					tr::lng_wiredgram_icon_pack_update_preserves(),
					st::boxDividerLabel),
				QMargins(
					st::boxRowPadding.left(),
					st::boxLittleSkip,
					st::boxRowPadding.right(),
					0));
		}

		const auto weakCheckbox = enableCheckbox
			? base::make_weak(enableCheckbox)
			: base::weak_qptr<Ui::Checkbox>();
		const auto weakBox = base::make_weak(box.get());
		const auto submitted = std::make_shared<bool>(false);
		const auto confirm = [=] {
			if (*submitted) {
				return;
			}
			*submitted = true;
			const auto enableAfterInstall = weakCheckbox
				? weakCheckbox->checked()
				: true;
			const auto result = Core::App().iconPacks().installFromBytes(
				*validatedBytes,
				enableAfterInstall);
			if (const auto strongBox = weakBox.get()) {
				strongBox->closeBox();
			}
			if (!result.ok()) {
				ShowIconPackErrorBox(show, result.errorCode);
				return;
			}
			const auto toastText = result.updated
				? tr::lng_wiredgram_icon_pack_updated_toast(
					tr::now,
					lt_name,
					metadata.packName)
				: tr::lng_wiredgram_icon_pack_installed_toast(
					tr::now,
					lt_name,
					metadata.packName);
			if (show && show->valid()) {
				show->showToast(toastText);
			} else if (const auto strongController = weakController.get()) {
				strongController->showToast(toastText);
			}
			if (onInstalled) {
				onInstalled(result);
			}
		};

		box->addButton(
			isUpdate
				? tr::lng_wiredgram_icon_pack_update_button()
				: tr::lng_wiredgram_icon_pack_install_button(),
			confirm);
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	});

	PresentBox(show, controller, std::move(box));
}

void ShowPreviewIconPackBox(
		std::shared_ptr<Ui::Show> show,
		Window::SessionController *controller,
		const IconPackArchive &archive) {
	const auto metadata = archive.metadata();
	const auto resolvedIconCount = archive.resolvedDesktopIconCount();
	const auto lottieCount = archive.lottieOverrideCount();
	const auto iconPx = style::ConvertScale(kDefaultPreviewIconPx);
	const auto dpr = std::max(1, style::DevicePixelRatio());
	auto samples = std::make_shared<std::vector<PreviewIconSample>>(
		RenderPreviewGridMasks(
			archive,
			kDefaultPreviewGridCount,
			iconPx,
			dpr));
	const auto weakController = base::make_weak(controller);

	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(tr::lng_wiredgram_icon_pack_preview_title());

		PopulateIconPackBoxDetails(
			box,
			weakController,
			metadata,
			false,
			QString(),
			resolvedIconCount,
			lottieCount,
			std::move(*samples));

		if (!metadata.attribution.isEmpty()) {
			box->addRow(
				object_ptr<Ui::FlatLabel>(
					box,
					rpl::single(metadata.attribution),
					st::boxDividerLabel),
				QMargins(
					st::boxRowPadding.left(),
					st::boxLittleSkip,
					st::boxRowPadding.right(),
					0));
		} else if (!metadata.license.isEmpty()) {
			box->addRow(
				object_ptr<Ui::FlatLabel>(
					box,
					rpl::single(metadata.license),
					st::boxDividerLabel),
				QMargins(
					st::boxRowPadding.left(),
					st::boxLittleSkip,
					st::boxRowPadding.right(),
					0));
		}

		box->addButton(tr::lng_close(), [=] {
			box->closeBox();
		});
	});

	PresentBox(show, controller, std::move(box));
}

void OpenIconPackFromFile(
		std::shared_ptr<Ui::Show> show,
		Window::SessionController *controller,
		const QString &filePath,
		Fn<void(const IconPackInstallResult &)> onInstalled) {
	auto prepared = PrepareIconPackInstallFromFile(
		Core::App().iconPacks(),
		filePath);
	ShowInstallIconPackBox(
		std::move(show),
		controller,
		std::move(prepared),
		std::move(onInstalled));
}

void OpenIconPackFromBytes(
		std::shared_ptr<Ui::Show> show,
		Window::SessionController *controller,
		QByteArray archiveBytes,
		Fn<void(const IconPackInstallResult &)> onInstalled) {
	auto prepared = PrepareIconPackInstallFromBytes(
		Core::App().iconPacks(),
		std::move(archiveBytes));
	ShowInstallIconPackBox(
		std::move(show),
		controller,
		std::move(prepared),
		std::move(onInstalled));
}

} // namespace WiredGram::IconPacks
