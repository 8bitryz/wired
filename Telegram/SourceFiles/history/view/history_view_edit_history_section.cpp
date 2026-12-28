/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/history_view_edit_history_section.h"

#include "base/timer.h"
#include "base/unixtime.h"
#include "core/shortcuts.h"
#include "core/ui_integration.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "info/profile/info_profile_values.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "profile/profile_back_button.h"
#include "ui/chat/chat_theme.h"
#include "ui/controls/userpic_button.h"
#include "ui/effects/animations.h"
#include "ui/round_rect.h"
#include "ui/text/format_values.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/shadow.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_deleted_archive_bridge.h"
#include "wiredgram/wiredgram_edit_history.h"

#include "styles/style_chat.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>

#include <algorithm>

namespace HistoryView {
namespace {

constexpr auto kSearchDelayMs = crl::time(250);
constexpr auto kMaxCardWidth = 640;
constexpr auto kCardOuterHorizontalPadding = 16;
constexpr auto kCardOuterVerticalPadding = 6;
constexpr auto kCardInnerHorizontalPadding = 14;
constexpr auto kCardInnerVerticalPadding = 10;
constexpr auto kCardRowSpacing = 6;

class RevisionCard final : public Ui::RpWidget {
public:
	RevisionCard(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const QString &headerText,
		const TextWithEntities &bodyText,
		const QString &metaText,
		bool outgoing);

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	Ui::RoundRect _background;
	object_ptr<Ui::FlatLabel> _header;
	object_ptr<Ui::LinkButton> _copy;
	object_ptr<Ui::FlatLabel> _body;
	object_ptr<Ui::FlatLabel> _meta;

};

RevisionCard::RevisionCard(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	const QString &headerText,
	const TextWithEntities &bodyText,
	const QString &metaText,
	bool outgoing)
: RpWidget(parent)
, _background(st::bubbleRadiusLarge, outgoing ? st::msgOutBg : st::msgInBg)
, _header(this, headerText, st::defaultFlatLabel)
, _copy(this, tr::lng_context_copy_text(tr::now), st::defaultLinkButton)
, _body(this, QString(), st::boxLabel)
, _meta(this, metaText, st::defaultSubTextLabel) {
	_body->setSelectable(true);
	_body->setMarkedText(
		bodyText,
		Core::TextContext({ .session = &controller->session() }));
	_copy->setClickedCallback([=, plain = bodyText.text] {
		if (const auto clipboard = QGuiApplication::clipboard()) {
			clipboard->setText(plain);
		}
		controller->showToast(tr::lng_text_copied(tr::now));
	});
}

void RevisionCard::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto cardWidth = std::min(
		std::max(0, width() - 2 * kCardOuterHorizontalPadding),
		kMaxCardWidth);
	const auto left = std::max(
		kCardOuterHorizontalPadding,
		(width() - cardWidth) / 2);
	const auto rect = QRect(
		left,
		kCardOuterVerticalPadding,
		cardWidth,
		std::max(0, height() - 2 * kCardOuterVerticalPadding));
	if (!rect.isEmpty()) {
		_background.paint(p, rect);
	}
}

int RevisionCard::resizeGetHeight(int newWidth) {
	const auto cardWidth = std::min(
		std::max(0, newWidth - 2 * kCardOuterHorizontalPadding),
		kMaxCardWidth);
	const auto left = std::max(
		kCardOuterHorizontalPadding,
		(newWidth - cardWidth) / 2);
	const auto innerLeft = left + kCardInnerHorizontalPadding;
	const auto innerWidth = std::max(
		1,
		cardWidth - 2 * kCardInnerHorizontalPadding);

	auto top = kCardOuterVerticalPadding + kCardInnerVerticalPadding;
	const auto copyWidth = _copy->width();
	const auto headerWidth = std::max(1, innerWidth - copyWidth - 12);
	_header->resizeToWidth(headerWidth);
	_header->moveToLeft(innerLeft, top, newWidth);
	_copy->moveToLeft(
		innerLeft + innerWidth - copyWidth,
		top,
		newWidth);
	top += std::max(_header->height(), _copy->height()) + kCardRowSpacing;

	_body->resizeToWidth(innerWidth);
	_body->moveToLeft(innerLeft, top, newWidth);
	top += _body->height() + kCardRowSpacing;

	_meta->resizeToWidth(innerWidth);
	_meta->moveToLeft(innerLeft, top, newWidth);
	top += _meta->height() + kCardInnerVerticalPadding + kCardOuterVerticalPadding;
	return top;
}

[[nodiscard]] QString FormatTimestamp(int64 unixTime) {
	if (unixTime <= 0) {
		return QString();
	}
	return Ui::FormatDateTime(base::unixtime::parse(TimeId(unixTime)));
}

[[nodiscard]] QString FormatRevisionHeader(
		int index,
		const QString &authorName) {
	const auto label = (index == 0)
		? tr::lng_wiredgram_edit_history_original(tr::now)
		: tr::lng_wiredgram_edit_history_version(
			tr::now,
			lt_count,
			index + 1);
	return authorName.trimmed().isEmpty()
		? label
		: u"%1 · %2"_q.arg(label, authorName.trimmed());
}

[[nodiscard]] QString FormatRevisionMeta(
		int index,
		int64 editDate,
		int64 capturedAt) {
	auto parts = QStringList();
	if (const auto editedStr = FormatTimestamp(editDate)
		; !editedStr.isEmpty()) {
		parts.push_back((index == 0)
			? tr::lng_wiredgram_edit_history_sent_at(
				tr::now,
				lt_date,
				editedStr)
			: tr::lng_wiredgram_edit_history_edited_at(
				tr::now,
				lt_date,
				editedStr));
	}
	if (const auto capturedStr = FormatTimestamp(capturedAt)
		; !capturedStr.isEmpty()) {
		parts.push_back(tr::lng_wiredgram_edit_history_captured_at(
			tr::now,
			lt_date,
			capturedStr));
	}
	return parts.join(u"  ·  "_q);
}

} // namespace

class EditHistoryWidget::FixedBar final : public Ui::RpWidget {
public:
	FixedBar(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer);

	[[nodiscard]] rpl::producer<> searchCancelRequests() const;
	[[nodiscard]] rpl::producer<QString> searchRequests() const;

	void setAnimatingMode(bool enabled);
	void setSubtitle(const QString &subtitle);
	void setSearchQuery(const QString &query);
	void goBack();
	void showSearch();
	bool setSearchFocus();
	[[nodiscard]] bool isSearchShown() const;

protected:
	void mousePressEvent(QMouseEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	void toggleSearch();
	void cancelSearch();
	void searchUpdated();
	void applySearch();
	void searchAnimationCallback();

	not_null<Window::SessionController*> _controller;
	object_ptr<Ui::InputField> _field;
	object_ptr<Profile::BackButton> _backButton;
	object_ptr<Ui::IconButton> _search;
	object_ptr<Ui::CrossButton> _cancel;

	Ui::Animations::Simple _searchShownAnimation;
	bool _searchShown = false;
	bool _animatingMode = false;
	base::Timer _searchTimer;

	rpl::event_stream<> _searchCancelRequests;
	rpl::event_stream<QString> _searchRequests;

};

EditHistoryWidget::FixedBar::FixedBar(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer)
: RpWidget(parent)
, _controller(controller)
, _field(this, st::defaultMultiSelectSearchField, tr::lng_dlg_filter())
, _backButton(this)
, _search(this, st::topBarSearch)
, _cancel(this, st::historyAdminLogCancelSearch) {
	_backButton->moveToLeft(0, 0);
	_backButton->setClickedCallback([=] { goBack(); });
	_search->setClickedCallback([=] { showSearch(); });
	_cancel->setClickedCallback([=] { cancelSearch(); });
	_field->hide();
	_field->cancelled() | rpl::on_next([=] {
		cancelSearch();
	}, _field->lifetime());
	_field->changes() | rpl::on_next([=] {
		searchUpdated();
	}, _field->lifetime());
	_field->submits() | rpl::on_next([=] {
		applySearch();
	}, _field->lifetime());
	_searchTimer.setCallback([=] { applySearch(); });

	_cancel->hide(anim::type::instant);

	_backButton->setText(tr::lng_wiredgram_edit_history_title(tr::now));
	_backButton->setWidget(Ui::CreateChild<Ui::UserpicButton>(
		_backButton.get(),
		peer,
		st::topBarInfoButton));
}

rpl::producer<> EditHistoryWidget::FixedBar::searchCancelRequests() const {
	return _searchCancelRequests.events();
}

rpl::producer<QString> EditHistoryWidget::FixedBar::searchRequests() const {
	return _searchRequests.events();
}

void EditHistoryWidget::FixedBar::setSubtitle(const QString &subtitle) {
	_backButton->setSubtext(subtitle);
}

void EditHistoryWidget::FixedBar::setSearchQuery(const QString &query) {
	_field->setText(query);
	if (!query.isEmpty() && !_searchShown) {
		toggleSearch();
	}
}

void EditHistoryWidget::FixedBar::goBack() {
	_controller->showBackFromStack();
}

void EditHistoryWidget::FixedBar::showSearch() {
	if (!_searchShown) {
		toggleSearch();
	}
}

bool EditHistoryWidget::FixedBar::setSearchFocus() {
	if (_searchShown) {
		_field->setFocus();
		return true;
	}
	return false;
}

bool EditHistoryWidget::FixedBar::isSearchShown() const {
	return _searchShown;
}

void EditHistoryWidget::FixedBar::toggleSearch() {
	_searchShown = !_searchShown;
	_cancel->toggle(_searchShown, anim::type::normal);
	_searchShownAnimation.start(
		[=] { searchAnimationCallback(); },
		_searchShown ? 0. : 1.,
		_searchShown ? 1. : 0.,
		st::historyAdminLogSearchSlideDuration);
	_search->setDisabled(_searchShown);
	if (_searchShown) {
		_field->show();
		_field->setFocus();
	} else {
		_searchCancelRequests.fire({});
	}
}

void EditHistoryWidget::FixedBar::searchAnimationCallback() {
	if (!_searchShownAnimation.animating()) {
		_field->setVisible(_searchShown);
		_search->setIconOverride(
			_searchShown ? &st::topBarSearch.icon : nullptr,
			_searchShown ? &st::topBarSearch.icon : nullptr);
		_search->setRippleColorOverride(
			_searchShown ? &st::topBarBg : nullptr);
		_search->setCursor(
			_searchShown ? style::cur_default : style::cur_pointer);
		_backButton->setOpacity(1.);
	}
	resizeToWidth(width());
}

void EditHistoryWidget::FixedBar::cancelSearch() {
	if (_searchShown) {
		if (!_field->getLastText().isEmpty()) {
			_field->clear();
			_field->setFocus();
			applySearch();
		} else {
			toggleSearch();
		}
	}
}

void EditHistoryWidget::FixedBar::searchUpdated() {
	if (_field->getLastText().isEmpty()) {
		applySearch();
	} else {
		_searchTimer.callOnce(kSearchDelayMs);
	}
}

void EditHistoryWidget::FixedBar::applySearch() {
	_searchRequests.fire_copy(_field->getLastText());
}

int EditHistoryWidget::FixedBar::resizeGetHeight(int newWidth) {
	const auto offset = st::historySendRight + st::lineWidth;
	const auto searchShownLeft = st::topBarArrowPadding.left();
	const auto searchHiddenLeft = newWidth - _search->width() - offset;
	const auto searchShown = _searchShownAnimation.value(_searchShown
		? 1.
		: 0.);
	const auto searchCurrentLeft = anim::interpolate(
		searchHiddenLeft,
		searchShownLeft,
		searchShown);
	_search->moveToLeft(searchCurrentLeft, 0);
	_backButton->setOpacity(1. - searchShown);
	_backButton->resizeToWidth(searchCurrentLeft);
	_backButton->moveToLeft(0, 0);

	const auto cancelLeft = newWidth - _cancel->width() - offset;
	_cancel->moveToLeft(cancelLeft, 0);

	const auto newHeight = _backButton->height();
	const auto fieldLeft = searchShownLeft + _search->width();
	_field->setGeometryToLeft(
		fieldLeft,
		st::historyAdminLogSearchTop,
		cancelLeft - fieldLeft,
		_field->height());

	return newHeight;
}

void EditHistoryWidget::FixedBar::setAnimatingMode(bool enabled) {
	if (_animatingMode != enabled) {
		_animatingMode = enabled;
		setCursor(_animatingMode ? style::cur_pointer : style::cur_default);
		if (_animatingMode) {
			setAttribute(Qt::WA_OpaquePaintEvent, false);
			hideChildren();
		} else {
			setAttribute(Qt::WA_OpaquePaintEvent);
			showChildren();
			_field->setVisible(_searchShown);
			_cancel->setVisible(_searchShown);
		}
		show();
	}
}

void EditHistoryWidget::FixedBar::paintEvent(QPaintEvent *e) {
	if (!_animatingMode) {
		auto p = QPainter(this);
		p.fillRect(e->rect(), st::topBarBg);
	}
}

void EditHistoryWidget::FixedBar::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		goBack();
	} else {
		RpWidget::mousePressEvent(e);
	}
}

EditHistoryMemento::EditHistoryMemento(not_null<PeerData*> peer, MsgId msgId)
: _peer(peer)
, _msgId(msgId) {
}

object_ptr<Window::SectionWidget> EditHistoryMemento::createWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Window::Column column,
		const QRect &geometry) {
	if (column == Window::Column::Third) {
		return nullptr;
	}
	auto result = object_ptr<EditHistoryWidget>(
		parent,
		controller,
		_peer,
		_msgId);
	result->setInternalState(geometry, this);
	return result;
}

EditHistoryWidget::EditHistoryWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	MsgId msgId)
: Window::SectionWidget(parent, controller, rpl::single<PeerData*>(peer))
, _peer(peer)
, _msgId(msgId)
, _fixedBar(this, controller, peer)
, _fixedBarShadow(this)
, _scroll(this, st::historyScroll) {
	Window::ChatThemeValueFromPeer(
		controller,
		peer
	) | rpl::on_next([=](std::shared_ptr<Ui::ChatTheme> &&theme) {
		_theme = std::move(theme);
		update();
	}, lifetime());

	Info::Profile::NameValue(peer) | rpl::on_next([=](QString name) {
		_peerName = std::move(name);
		rebuildList();
	}, lifetime());

	_fixedBar->move(0, 0);
	_fixedBar->resizeToWidth(width());
	_fixedBar->searchCancelRequests() | rpl::on_next([=] {
		setInnerFocus();
	}, lifetime());
	_fixedBar->searchRequests() | rpl::on_next([=](const QString &query) {
		applySearch(query);
	}, lifetime());
	_fixedBar->show();
	_fixedBarShadow->raise();

	controller->adaptive().value() | rpl::on_next([=] {
		updateAdaptiveLayout();
	}, lifetime());

	_content = _scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(_scroll));
	_scroll->move(0, _fixedBar->height());
	_scroll->show();

	session().wiredgramEditHistory().revisionsChanged(
	) | rpl::on_next([=](const std::pair<uint64, int64> &key) {
		if (key.first == _peer->id.value
			&& (key.second == 0 || key.second == _msgId.bare)) {
			rebuildList();
		}
	}, lifetime());

	setupShortcuts();
	rebuildList();
}

EditHistoryWidget::~EditHistoryWidget() = default;

not_null<PeerData*> EditHistoryWidget::peer() const {
	return _peer;
}

MsgId EditHistoryWidget::msgId() const {
	return _msgId;
}

Dialogs::RowDescriptor EditHistoryWidget::activeChat() const {
	return {
		_peer->owner().history(_peer),
		FullMsgId(_peer->id, _msgId),
	};
}

QPixmap EditHistoryWidget::grabForShowAnimation(
		const Window::SectionSlideParams &params) {
	if (params.withTopBarShadow) {
		_fixedBarShadow->hide();
	}
	auto result = Ui::GrabWidget(this);
	if (params.withTopBarShadow) {
		_fixedBarShadow->show();
	}
	return result;
}

bool EditHistoryWidget::showInternal(
		not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) {
	if (const auto other = dynamic_cast<EditHistoryMemento*>(memento.get())) {
		if (other->peer() == _peer && other->msgId() == _msgId) {
			setInternalState(geometry(), other);
			return true;
		}
	}
	return false;
}

std::shared_ptr<Window::SectionMemento> EditHistoryWidget::createMemento() {
	auto result = std::make_shared<EditHistoryMemento>(_peer, _msgId);
	result->setScrollTop(_scroll->scrollTop());
	result->setSearchQuery(_searchQuery);
	return result;
}

auto EditHistoryWidget::createIdentityMemento()
-> std::shared_ptr<Window::SectionMemento> {
	return std::make_shared<EditHistoryMemento>(_peer, _msgId);
}

void EditHistoryWidget::setInternalState(
		const QRect &geometry,
		not_null<EditHistoryMemento*> memento) {
	setGeometry(geometry);
	Ui::SendPendingMoveResizeEvents(this);
	if (!memento->searchQuery().isEmpty()) {
		_fixedBar->setSearchQuery(memento->searchQuery());
		applySearch(memento->searchQuery());
	}
	_scroll->scrollToY(memento->scrollTop());
}

bool EditHistoryWidget::floatPlayerHandleWheelEvent(QEvent *e) {
	return _scroll->viewportEvent(e);
}

QRect EditHistoryWidget::floatPlayerAvailableRect() {
	return mapToGlobal(_scroll->geometry());
}

void EditHistoryWidget::resizeEvent(QResizeEvent *e) {
	if (!width() || !height()) {
		return;
	}
	const auto contentWidth = width();
	const auto delta = takeTopDelta();
	const auto newScrollTop = _scroll->scrollTop() + delta;

	_fixedBar->resizeToWidth(contentWidth);
	_fixedBarShadow->resize(contentWidth, st::lineWidth);

	const auto scrollHeight = std::max(0, height() - _fixedBar->height());
	_scroll->setGeometry(0, _fixedBar->height(), contentWidth, scrollHeight);
	if (_content) {
		_content->resizeToWidth(contentWidth);
	}
	if (delta && !_scroll->isHidden()) {
		_scroll->scrollToY(newScrollTop);
	}
}

void EditHistoryWidget::paintEvent(QPaintEvent *e) {
	if (animatingShow()) {
		SectionWidget::paintEvent(e);
		return;
	} else if (controller()->contentOverlapped(this, e)) {
		return;
	}
	if (_theme) {
		SectionWidget::PaintBackground(
			controller(),
			_theme.get(),
			this,
			e->rect());
	} else {
		auto p = QPainter(this);
		p.fillRect(e->rect(), st::windowBg);
	}
}

void EditHistoryWidget::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		if (!_fixedBar->isSearchShown()) {
			_fixedBar->goBack();
		}
		return;
	}
	SectionWidget::keyPressEvent(e);
}

void EditHistoryWidget::showAnimatedHook(
		const Window::SectionSlideParams &params) {
	_fixedBar->setAnimatingMode(true);
	if (params.withTopBarShadow) {
		_fixedBarShadow->show();
	}
}

void EditHistoryWidget::showFinishedHook() {
	_fixedBar->setAnimatingMode(false);
}

void EditHistoryWidget::doSetInnerFocus() {
	if (!_fixedBar->setSearchFocus()) {
		setFocus();
	}
}

void EditHistoryWidget::updateAdaptiveLayout() {
	_fixedBarShadow->moveToLeft(
		controller()->adaptive().isOneColumn()
			? 0
			: st::lineWidth,
		_fixedBar->height());
}

void EditHistoryWidget::setupShortcuts() {
	Shortcuts::Requests(
	) | rpl::filter([=] {
		return Ui::AppInFocus()
			&& Ui::InFocusChain(this)
			&& !controller()->isLayerShown()
			&& isActiveWindow();
	}) | rpl::on_next([=](not_null<Shortcuts::Request*> request) {
		using Command = Shortcuts::Command;
		request->check(Command::Search, 2) && request->handle([=] {
			_fixedBar->showSearch();
			return true;
		});
	}, lifetime());
}

void EditHistoryWidget::applySearch(const QString &query) {
	if (_searchQuery == query) {
		return;
	}
	_searchQuery = query;
	rebuildList();
}

void EditHistoryWidget::rebuildList() {
	auto &archive = session().wiredgramEditHistory();
	const auto listed = archive.listRevisions(
		_peer->id.value,
		_msgId.bare,
		int64(base::unixtime::now()));
	const auto allRevisions = listed
		? listed.value
		: std::vector<WiredGram::SavedEditRevision>();
	const auto needle = _searchQuery.trimmed();
	auto filtered = std::vector<std::pair<int, WiredGram::SavedEditRevision>>();
	filtered.reserve(allRevisions.size());
	for (auto i = 0; i < int(allRevisions.size()); ++i) {
		const auto &rev = allRevisions[size_t(i)];
		if (needle.isEmpty()
			|| rev.formattedText.text.contains(needle, Qt::CaseInsensitive)
			|| rev.meta.authorName.contains(needle, Qt::CaseInsensitive)) {
			filtered.emplace_back(i, rev);
		}
	}

	const auto countText = tr::lng_wiredgram_edit_history_count(
		tr::now,
		lt_count,
		int(allRevisions.size()));
	_fixedBar->setSubtitle(_peerName.isEmpty()
		? countText
		: u"%1 · %2"_q.arg(_peerName, countText));

	auto container = object_ptr<Ui::VerticalLayout>(_scroll);
	const auto raw = container.data();
	raw->add(object_ptr<Ui::FixedHeightWidget>(raw, 8));

	for (const auto &[originalIndex, rev] : filtered) {
		raw->add(object_ptr<RevisionCard>(
			raw,
			controller(),
			FormatRevisionHeader(originalIndex, rev.meta.authorName),
			WiredGram::FromArchiveText(rev.formattedText),
			FormatRevisionMeta(originalIndex, rev.editDate, rev.capturedAt),
			rev.meta.outgoing));
	}

	auto showedCurrent = false;
	if (const auto liveItem = session().data().message(_peer, _msgId)) {
		const auto currentText = liveItem->originalText();
		const auto query = _searchQuery.trimmed();
		const auto matchesCurrent = query.isEmpty()
			|| currentText.text.contains(query, Qt::CaseInsensitive);
		if (!currentText.text.trimmed().isEmpty() && matchesCurrent) {
			const auto edited = liveItem->Get<HistoryMessageEdited>();
			const auto currentDate = (edited && edited->date > 0)
				? int64(edited->date)
				: int64(liveItem->date());
			const auto authorName = liveItem->author()->name().trimmed();
			const auto header = authorName.isEmpty()
				? tr::lng_wiredgram_edit_history_current(tr::now)
				: u"%1 · %2"_q.arg(
					tr::lng_wiredgram_edit_history_current(tr::now),
					authorName);
			const auto dateStr = FormatTimestamp(currentDate);
			const auto meta = dateStr.isEmpty()
				? QString()
				: tr::lng_wiredgram_edit_history_edited_at(
					tr::now,
					lt_date,
					dateStr);
			raw->add(object_ptr<RevisionCard>(
				raw,
				controller(),
				header,
				currentText,
				meta,
				liveItem->out()));
			showedCurrent = true;
		}
	}

	if (filtered.empty() && !showedCurrent) {
		const auto emptyText = _searchQuery.trimmed().isEmpty()
			? tr::lng_wiredgram_edit_history_empty(tr::now)
			: tr::lng_wiredgram_edit_history_empty_search(tr::now);
		raw->add(
			object_ptr<Ui::FlatLabel>(
				raw,
				emptyText,
				st::defaultSubTextLabel),
			QMargins(24, 32, 24, 32),
			style::al_top);
	}

	raw->add(object_ptr<Ui::FixedHeightWidget>(raw, 12));

	_content = _scroll->setOwnedWidget(std::move(container));
	if (width() > 0) {
		_content->resizeToWidth(width());
	}
}

} // namespace HistoryView
