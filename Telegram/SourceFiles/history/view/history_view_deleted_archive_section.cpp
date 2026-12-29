/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/history_view_deleted_archive_section.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "boxes/share_box.h"
#include "chat_helpers/message_field.h"
#include "core/shortcuts.h"
#include "core/ui_integration.h"
#include "data/data_channel.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item_helpers.h"
#include "info/profile/info_profile_values.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "profile/profile_back_button.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/chat_theme.h"
#include "ui/controls/userpic_button.h"
#include "ui/effects/animations.h"
#include "ui/round_rect.h"
#include "ui/text/format_values.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/shadow.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_archive_manager.h"
#include "wiredgram/wiredgram_deleted_archive.h"
#include "wiredgram/wiredgram_deleted_archive_bridge.h"

#include "styles/style_chat.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtGui/QClipboard>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>

#include <rpl/map.h>

#include <algorithm>

namespace HistoryView {
namespace {

constexpr auto kSearchDelayMs = crl::time(250);
constexpr auto kMaxViewerMessages = 1000;

[[nodiscard]] QString FormatTimestamp(int64 unixTime) {
	if (unixTime <= 0) {
		return QString();
	}
	return Ui::FormatDateTime(base::unixtime::parse(TimeId(unixTime)));
}

[[nodiscard]] QString FormatDeletedHeader(
		const WiredGram::ArchivedDeletedMessage &message) {
	const auto author = message.meta.authorName.trimmed();
	auto result = author.isEmpty()
		? tr::lng_wiredgram_view_deleted_unknown_author(tr::now)
		: author;
	const auto mediaSummary = message.meta.mediaSummary.trimmed();
	if (!mediaSummary.isEmpty() && !message.formattedText.text.isEmpty()) {
		result += u" · %1"_q.arg(mediaSummary);
	}
	return result;
}

[[nodiscard]] QString FormatDeletedMeta(
		const WiredGram::ArchivedDeletedMessage &message) {
	auto parts = QStringList();
	if (const auto sentStr = FormatTimestamp(message.meta.sentAt)
		; !sentStr.isEmpty()) {
		parts.push_back(tr::lng_wiredgram_edit_history_sent_at(
			tr::now,
			lt_date,
			sentStr));
	}
	if (const auto capturedStr = FormatTimestamp(message.deletedAt)
		; !capturedStr.isEmpty()) {
		parts.push_back(tr::lng_wiredgram_edit_history_captured_at(
			tr::now,
			lt_date,
			capturedStr));
	}
	return parts.join(u"  ·  "_q);
}

[[nodiscard]] TextWithEntities BuildCardBodyText(
		const WiredGram::ArchivedDeletedMessage &message) {
	if (!message.formattedText.text.isEmpty()) {
		return WiredGram::FromArchiveText(message.formattedText);
	}
	return WiredGram::FromArchiveText(
		WiredGram::DeletedMessageArchive::BuildFallbackDisplayText(message));
}

class DeletedMessageCard final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void(bool)> onSelectionChanged;
		Fn<void()> onCopy;
		Fn<void()> onForward;
		Fn<void()> onDelete;
	};

	DeletedMessageCard(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const WiredGram::ArchivedDeletedMessage &message,
		bool selected,
		bool allowsForwarding,
		Callbacks callbacks);

	void setSelected(bool selected);
	[[nodiscard]] bool selected() const;
	[[nodiscard]] int64 msgId() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	const int64 _msgId = 0;
	const bool _outgoing = false;
	const bool _allowsForwarding = true;
	bool _selected = false;
	Callbacks _callbacks;
	Ui::RoundRect _background;
	Ui::RoundRect _selectedBackground;
	object_ptr<Ui::Checkbox> _checkbox;
	object_ptr<Ui::FlatLabel> _header;
	object_ptr<Ui::FlatLabel> _body;
	object_ptr<Ui::FlatLabel> _meta;
	base::unique_qptr<Ui::PopupMenu> _contextMenu;

};

DeletedMessageCard::DeletedMessageCard(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	const WiredGram::ArchivedDeletedMessage &message,
	bool selected,
	bool allowsForwarding,
	Callbacks callbacks)
: RpWidget(parent)
, _msgId(message.meta.msgId)
, _outgoing(message.meta.outgoing)
, _allowsForwarding(allowsForwarding)
, _selected(selected)
, _callbacks(std::move(callbacks))
, _background(st::bubbleRadiusLarge, _outgoing ? st::msgOutBg : st::msgInBg)
, _selectedBackground(
	st::bubbleRadiusLarge,
	_outgoing ? st::msgOutBgSelected : st::msgInBgSelected)
, _checkbox(this, QString(), selected, st::defaultCheckbox)
, _header(this, FormatDeletedHeader(message), st::defaultFlatLabel)
, _body(this, QString(), st::boxLabel)
, _meta(this, FormatDeletedMeta(message), st::defaultSubTextLabel) {
	_body->setSelectable(_allowsForwarding);
	_body->setMarkedText(
		BuildCardBodyText(message),
		Core::TextContext({ .session = &controller->session() }));
	_checkbox->checkedChanges() | rpl::on_next([=](bool checked) {
		if (_selected != checked) {
			_selected = checked;
			update();
			if (_callbacks.onSelectionChanged) {
				_callbacks.onSelectionChanged(checked);
			}
		}
	}, _checkbox->lifetime());
}

void DeletedMessageCard::setSelected(bool selected) {
	if (_selected == selected) {
		return;
	}
	_selected = selected;
	if (_checkbox->checked() != selected) {
		_checkbox->setChecked(selected);
	}
	update();
}

bool DeletedMessageCard::selected() const {
	return _selected;
}

int64 DeletedMessageCard::msgId() const {
	return _msgId;
}

void DeletedMessageCard::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.setOpacity(1.);
	const auto &outer = st::historyDeletedArchiveCardOuterPadding;
	const auto cardWidth = std::min(
		std::max(0, width() - outer.left() - outer.right()),
		st::historyDeletedArchiveCardMaxWidth);
	const auto left = std::max(
		outer.left(),
		(width() - cardWidth) / 2);
	const auto rect = QRect(
		left,
		outer.top(),
		cardWidth,
		std::max(0, height() - outer.top() - outer.bottom()));
	if (!rect.isEmpty()) {
		if (_selected) {
			_selectedBackground.paint(p, rect);
		} else {
			_background.paint(p, rect);
		}
	}
}

void DeletedMessageCard::contextMenuEvent(QContextMenuEvent *e) {
	_contextMenu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto selectLabel = _selected
		? tr::lng_context_clear_selection(tr::now)
		: tr::lng_context_select_msg(tr::now);
	_contextMenu->addAction(selectLabel, [=] {
		const auto next = !_selected;
		setSelected(next);
		if (_callbacks.onSelectionChanged) {
			_callbacks.onSelectionChanged(next);
		}
	}, &st::menuIconSelect);
	if (_allowsForwarding) {
		_contextMenu->addAction(tr::lng_context_copy_text(tr::now), [=] {
			if (_callbacks.onCopy) {
				_callbacks.onCopy();
			}
		}, &st::menuIconCopy);
		_contextMenu->addAction(tr::lng_context_forward_msg(tr::now), [=] {
			if (_callbacks.onForward) {
				_callbacks.onForward();
			}
		}, &st::menuIconForward);
	}
	_contextMenu->addSeparator();
	_contextMenu->addAction(tr::lng_context_delete_msg(tr::now), [=] {
		if (_callbacks.onDelete) {
			_callbacks.onDelete();
		}
	}, &st::menuIconDelete);
	_contextMenu->popup(e->globalPos());
}

int DeletedMessageCard::resizeGetHeight(int newWidth) {
	const auto &outer = st::historyDeletedArchiveCardOuterPadding;
	const auto &inner = st::historyDeletedArchiveCardInnerPadding;
	const auto rowSkip = st::historyDeletedArchiveCardRowSkip;
	const auto checkSkip = st::historyDeletedArchiveCardCheckSkip;
	const auto cardWidth = std::min(
		std::max(0, newWidth - outer.left() - outer.right()),
		st::historyDeletedArchiveCardMaxWidth);
	const auto left = std::max(
		outer.left(),
		(newWidth - cardWidth) / 2);
	const auto innerLeft = left + inner.left();
	const auto innerWidth = std::max(
		1,
		cardWidth - inner.left() - inner.right());

	auto top = outer.top() + inner.top();
	const auto checkWidth = _checkbox->width();
	const auto headerLeft = innerLeft + checkWidth + checkSkip;
	const auto headerWidth = std::max(1, innerWidth - checkWidth - checkSkip);
	_header->resizeToWidth(headerWidth);
	const auto headerRowHeight = std::max(
		_checkbox->height(),
		_header->height());
	_checkbox->moveToLeft(
		innerLeft,
		top + (headerRowHeight - _checkbox->height()) / 2,
		newWidth);
	_header->moveToLeft(
		headerLeft,
		top + (headerRowHeight - _header->height()) / 2,
		newWidth);
	top += headerRowHeight + rowSkip;

	_body->resizeToWidth(innerWidth);
	_body->moveToLeft(innerLeft, top, newWidth);
	top += _body->height() + rowSkip;

	_meta->resizeToWidth(innerWidth);
	_meta->moveToLeft(innerLeft, top, newWidth);
	top += _meta->height() + inner.bottom() + outer.bottom();
	return top;
}

} // namespace

class DeletedArchiveWidget::FixedBar final : public Ui::RpWidget {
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

class DeletedArchiveWidget::SelectionBar final : public Ui::RpWidget {
public:
	SelectionBar(QWidget *parent);

	void setState(int selectedCount, int totalCount, bool allowsForwarding);

	[[nodiscard]] rpl::producer<> copyClicks() const;
	[[nodiscard]] rpl::producer<> forwardClicks() const;
	[[nodiscard]] rpl::producer<> deleteClicks() const;
	[[nodiscard]] rpl::producer<> selectAllClicks() const;
	[[nodiscard]] rpl::producer<> cancelClicks() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

private:
	object_ptr<Ui::FlatLabel> _count;
	object_ptr<Ui::RoundButton> _copy;
	object_ptr<Ui::RoundButton> _forward;
	object_ptr<Ui::RoundButton> _delete;
	object_ptr<Ui::RoundButton> _selectAll;
	object_ptr<Ui::RoundButton> _cancel;

};

DeletedArchiveWidget::FixedBar::FixedBar(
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

	_backButton->setText(tr::lng_wiredgram_view_deleted_title(tr::now));
	_backButton->setWidget(Ui::CreateChild<Ui::UserpicButton>(
		_backButton.get(),
		peer,
		st::topBarInfoButton));
}

rpl::producer<> DeletedArchiveWidget::FixedBar::searchCancelRequests() const {
	return _searchCancelRequests.events();
}

rpl::producer<QString> DeletedArchiveWidget::FixedBar::searchRequests() const {
	return _searchRequests.events();
}

void DeletedArchiveWidget::FixedBar::setSubtitle(const QString &subtitle) {
	_backButton->setSubtext(subtitle);
}

void DeletedArchiveWidget::FixedBar::setSearchQuery(const QString &query) {
	_field->setText(query);
	if (!query.isEmpty() && !_searchShown) {
		toggleSearch();
	}
}

void DeletedArchiveWidget::FixedBar::goBack() {
	_controller->showBackFromStack();
}

void DeletedArchiveWidget::FixedBar::showSearch() {
	if (!_searchShown) {
		toggleSearch();
	}
}

bool DeletedArchiveWidget::FixedBar::setSearchFocus() {
	if (_searchShown) {
		_field->setFocus();
		return true;
	}
	return false;
}

bool DeletedArchiveWidget::FixedBar::isSearchShown() const {
	return _searchShown;
}

void DeletedArchiveWidget::FixedBar::toggleSearch() {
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

void DeletedArchiveWidget::FixedBar::searchAnimationCallback() {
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

void DeletedArchiveWidget::FixedBar::cancelSearch() {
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

void DeletedArchiveWidget::FixedBar::searchUpdated() {
	if (_field->getLastText().isEmpty()) {
		applySearch();
	} else {
		_searchTimer.callOnce(kSearchDelayMs);
	}
}

void DeletedArchiveWidget::FixedBar::applySearch() {
	_searchRequests.fire_copy(_field->getLastText());
}

int DeletedArchiveWidget::FixedBar::resizeGetHeight(int newWidth) {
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

void DeletedArchiveWidget::FixedBar::setAnimatingMode(bool enabled) {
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

void DeletedArchiveWidget::FixedBar::paintEvent(QPaintEvent *e) {
	if (!_animatingMode) {
		auto p = QPainter(this);
		p.fillRect(e->rect(), st::topBarBg);
	}
}

void DeletedArchiveWidget::FixedBar::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		goBack();
	} else {
		RpWidget::mousePressEvent(e);
	}
}

DeletedArchiveWidget::SelectionBar::SelectionBar(QWidget *parent)
: RpWidget(parent)
, _count(this, QString(), st::defaultFlatLabel)
, _copy(this, tr::lng_context_copy_text(), st::topBarClearButton)
, _forward(this, tr::lng_selected_forward(), st::topBarClearButton)
, _delete(this, tr::lng_selected_delete(), st::attentionBoxButton)
, _selectAll(this, tr::lng_wiredgram_view_deleted_select_all(), st::topBarClearButton)
, _cancel(this, tr::lng_selected_clear(), st::topBarClearButton) {
}

void DeletedArchiveWidget::SelectionBar::setState(
		int selectedCount,
		int totalCount,
		bool allowsForwarding) {
	_count->setText(tr::lng_wiredgram_view_deleted_selected_count(
		tr::now,
		lt_count,
		selectedCount));
	_copy->setVisible(allowsForwarding);
	_forward->setVisible(allowsForwarding);
	const auto allSelected = (totalCount > 0) && (selectedCount >= totalCount);
	_selectAll->setText(allSelected
		? tr::lng_context_clear_selection()
		: tr::lng_wiredgram_view_deleted_select_all());
	resizeToWidth(width());
}

rpl::producer<> DeletedArchiveWidget::SelectionBar::copyClicks() const {
	return _copy->clicks() | rpl::to_empty;
}

rpl::producer<> DeletedArchiveWidget::SelectionBar::forwardClicks() const {
	return _forward->clicks() | rpl::to_empty;
}

rpl::producer<> DeletedArchiveWidget::SelectionBar::deleteClicks() const {
	return _delete->clicks() | rpl::to_empty;
}

rpl::producer<> DeletedArchiveWidget::SelectionBar::selectAllClicks() const {
	return _selectAll->clicks() | rpl::to_empty;
}

rpl::producer<> DeletedArchiveWidget::SelectionBar::cancelClicks() const {
	return _cancel->clicks() | rpl::to_empty;
}

void DeletedArchiveWidget::SelectionBar::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), st::topBarBg);
}

int DeletedArchiveWidget::SelectionBar::resizeGetHeight(int newWidth) {
	const auto barHeight = st::historyDeletedArchiveSelectionBarHeight;
	const auto padding = st::historyDeletedArchiveSelectionBarPadding;
	const auto gap = st::historyDeletedArchiveSelectionBarButtonSkip;
	auto right = newWidth - padding;
	const auto placeRight = [&](not_null<Ui::RoundButton*> button) {
		if (button->isHidden()) {
			return;
		}
		right -= button->width();
		button->moveToLeft(
			right,
			(barHeight - button->height()) / 2,
			newWidth);
		right -= gap;
	};
	placeRight(_cancel.data());
	placeRight(_selectAll.data());
	placeRight(_delete.data());
	placeRight(_forward.data());
	placeRight(_copy.data());

	const auto countWidth = std::max(1, right - padding);
	_count->resizeToWidth(countWidth);
	_count->moveToLeft(
		padding,
		(barHeight - _count->height()) / 2,
		newWidth);
	return barHeight;
}

DeletedArchiveMemento::DeletedArchiveMemento(
	not_null<PeerData*> peer,
	MsgId topicRootId)
: _peer(peer)
, _topicRootId(topicRootId) {
}

object_ptr<Window::SectionWidget> DeletedArchiveMemento::createWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Window::Column column,
		const QRect &geometry) {
	if (column == Window::Column::Third) {
		return nullptr;
	}
	auto result = object_ptr<DeletedArchiveWidget>(
		parent,
		controller,
		_peer,
		_topicRootId);
	result->setInternalState(geometry, this);
	return result;
}

DeletedArchiveWidget::DeletedArchiveWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	MsgId topicRootId)
: Window::SectionWidget(parent, controller, rpl::single<PeerData*>(peer))
, _peer(peer)
, _topicRootId(topicRootId)
, _fixedBar(this, controller, peer)
, _selectionBar(this)
, _fixedBarShadow(this)
, _scroll(this, st::historyScroll) {
	if (_topicRootId) {
		if (const auto topic = _peer->forumTopicFor(_topicRootId)) {
			_topicTitle = topic->title().trimmed();
		}
	}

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

	_selectionBar->hide();
	_selectionBar->copyClicks() | rpl::on_next([=] {
		copyMessages(selectedMessages());
	}, lifetime());
	_selectionBar->forwardClicks() | rpl::on_next([=] {
		forwardMessages(selectedMessages());
	}, lifetime());
	_selectionBar->deleteClicks() | rpl::on_next([=] {
		auto ids = std::vector<MsgId>();
		ids.reserve(_selectedIds.size());
		for (const auto &msg : _visibleMessages) {
			if (_selectedIds.contains(msg.meta.msgId)) {
				ids.push_back(MsgId(msg.meta.msgId));
			}
		}
		confirmDeleteMessages(std::move(ids));
	}, lifetime());
	_selectionBar->selectAllClicks() | rpl::on_next([=] {
		toggleSelectAll();
	}, lifetime());
	_selectionBar->cancelClicks() | rpl::on_next([=] {
		clearSelection();
	}, lifetime());

	_fixedBarShadow->raise();

	controller->adaptive().value() | rpl::on_next([=] {
		updateAdaptiveLayout();
	}, lifetime());

	_content = _scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(_scroll));
	_scroll->move(0, _fixedBar->height());
	_scroll->show();

	session().wiredgramArchiveManager().archiveChanged(
	) | rpl::on_next([=] {
		rebuildList();
	}, lifetime());

	setupShortcuts();
	rebuildList();
}

DeletedArchiveWidget::~DeletedArchiveWidget() = default;

not_null<PeerData*> DeletedArchiveWidget::peer() const {
	return _peer;
}

MsgId DeletedArchiveWidget::topicRootId() const {
	return _topicRootId;
}

Dialogs::RowDescriptor DeletedArchiveWidget::activeChat() const {
	if (_topicRootId) {
		if (const auto topic = _peer->forumTopicFor(_topicRootId)) {
			return { topic, FullMsgId() };
		}
	}
	return {
		_peer->owner().history(_peer),
		FullMsgId(),
	};
}

QPixmap DeletedArchiveWidget::grabForShowAnimation(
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

bool DeletedArchiveWidget::showInternal(
		not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) {
	if (const auto other = dynamic_cast<DeletedArchiveMemento*>(memento.get())) {
		if (other->peer() == _peer && other->topicRootId() == _topicRootId) {
			setInternalState(geometry(), other);
			return true;
		}
	}
	return false;
}

std::shared_ptr<Window::SectionMemento> DeletedArchiveWidget::createMemento() {
	auto result = std::make_shared<DeletedArchiveMemento>(_peer, _topicRootId);
	result->setScrollTop(_scroll->scrollTop());
	result->setSearchQuery(_searchQuery);
	return result;
}

auto DeletedArchiveWidget::createIdentityMemento()
-> std::shared_ptr<Window::SectionMemento> {
	return std::make_shared<DeletedArchiveMemento>(_peer, _topicRootId);
}

void DeletedArchiveWidget::setInternalState(
		const QRect &geometry,
		not_null<DeletedArchiveMemento*> memento) {
	setGeometry(geometry);
	Ui::SendPendingMoveResizeEvents(this);
	if (!memento->searchQuery().isEmpty()) {
		_fixedBar->setSearchQuery(memento->searchQuery());
		applySearch(memento->searchQuery());
	}
	_scroll->scrollToY(memento->scrollTop());
}

bool DeletedArchiveWidget::floatPlayerHandleWheelEvent(QEvent *e) {
	return _scroll->viewportEvent(e);
}

QRect DeletedArchiveWidget::floatPlayerAvailableRect() {
	return mapToGlobal(_scroll->geometry());
}

void DeletedArchiveWidget::resizeEvent(QResizeEvent *e) {
	if (!width() || !height()) {
		return;
	}
	const auto contentWidth = width();
	const auto delta = takeTopDelta();
	const auto newScrollTop = _scroll->scrollTop() + delta;

	_fixedBar->resizeToWidth(contentWidth);
	auto topOffset = _fixedBar->height();
	if (!_selectionBar->isHidden()) {
		_selectionBar->resizeToWidth(contentWidth);
		_selectionBar->move(0, topOffset);
		topOffset += _selectionBar->height();
	}
	_fixedBarShadow->resize(contentWidth, st::lineWidth);
	_fixedBarShadow->moveToLeft(
		controller()->adaptive().isOneColumn() ? 0 : st::lineWidth,
		topOffset);

	const auto scrollHeight = std::max(0, height() - topOffset);
	_scroll->setGeometry(0, topOffset, contentWidth, scrollHeight);
	if (_content) {
		_content->resizeToWidth(contentWidth);
	}
	if (delta && !_scroll->isHidden()) {
		_scroll->scrollToY(newScrollTop);
	}
}

void DeletedArchiveWidget::paintEvent(QPaintEvent *e) {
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

void DeletedArchiveWidget::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		if (!_selectedIds.empty()) {
			clearSelection();
			return;
		}
		if (!_fixedBar->isSearchShown()) {
			_fixedBar->goBack();
		}
		return;
	}
	SectionWidget::keyPressEvent(e);
}

void DeletedArchiveWidget::showAnimatedHook(
		const Window::SectionSlideParams &params) {
	_fixedBar->setAnimatingMode(true);
	if (params.withTopBarShadow) {
		_fixedBarShadow->show();
	}
}

void DeletedArchiveWidget::showFinishedHook() {
	_fixedBar->setAnimatingMode(false);
}

void DeletedArchiveWidget::doSetInnerFocus() {
	if (!_fixedBar->setSearchFocus()) {
		setFocus();
	}
}

void DeletedArchiveWidget::updateAdaptiveLayout() {
	const auto topOffset = _fixedBar->height()
		+ (_selectionBar->isHidden() ? 0 : _selectionBar->height());
	_fixedBarShadow->moveToLeft(
		controller()->adaptive().isOneColumn() ? 0 : st::lineWidth,
		topOffset);
}

void DeletedArchiveWidget::updateSelectionBar() {
	const auto hasSelection = !_selectedIds.empty();
	const auto wasHidden = _selectionBar->isHidden();
	if (hasSelection) {
		_selectionBar->setState(
			int(_selectedIds.size()),
			int(_visibleMessages.size()),
			_peer->allowsForwarding());
		_selectionBar->show();
		_selectionBar->raise();
		_fixedBarShadow->raise();
	} else {
		_selectionBar->hide();
	}
	if (wasHidden != _selectionBar->isHidden() && width() > 0 && height() > 0) {
		resizeEvent(nullptr);
	}
}

void DeletedArchiveWidget::setupShortcuts() {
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

void DeletedArchiveWidget::applySearch(const QString &query) {
	if (_searchQuery == query) {
		return;
	}
	_searchQuery = query;
	rebuildList();
}

void DeletedArchiveWidget::setItemSelected(int64 msgId, bool selected) {
	if (selected) {
		_selectedIds.insert(msgId);
	} else {
		_selectedIds.erase(msgId);
	}
	updateSelectionBar();
}

void DeletedArchiveWidget::toggleSelectAll() {
	const auto allSelected = !_visibleMessages.empty()
		&& (_selectedIds.size() >= _visibleMessages.size());
	_selectedIds.clear();
	if (!allSelected) {
		for (const auto &msg : _visibleMessages) {
			_selectedIds.insert(msg.meta.msgId);
		}
	}
	rebuildList();
}

void DeletedArchiveWidget::clearSelection() {
	if (_selectedIds.empty()) {
		return;
	}
	_selectedIds.clear();
	rebuildList();
}

auto DeletedArchiveWidget::selectedMessages() const
-> std::vector<WiredGram::ArchivedDeletedMessage> {
	auto result = std::vector<WiredGram::ArchivedDeletedMessage>();
	result.reserve(_selectedIds.size());
	for (const auto &msg : _visibleMessages) {
		if (_selectedIds.contains(msg.meta.msgId)) {
			result.push_back(msg);
		}
	}
	return result;
}

void DeletedArchiveWidget::copyMessages(
		const std::vector<WiredGram::ArchivedDeletedMessage> &messages) {
	if (messages.empty() || !_peer->allowsForwarding()) {
		return;
	}
	const auto text = WiredGram::DeletedMessageArchive::FormatMessagesForCopy(
		messages,
		&FormatTimestamp);
	if (text.isEmpty()) {
		return;
	}
	if (const auto clipboard = QGuiApplication::clipboard()) {
		clipboard->setText(text);
	}
	controller()->showToast(tr::lng_text_copied(tr::now));
	if (!_selectedIds.empty()) {
		clearSelection();
	}
}

void DeletedArchiveWidget::forwardMessages(
		const std::vector<WiredGram::ArchivedDeletedMessage> &messages) {
	if (messages.empty()
		|| !_peer->allowsForwarding()
		|| controller()->showFrozenError()) {
		return;
	}
	const auto formatted = WiredGram::DeletedMessageArchive::FormatMessagesForForward(
		messages,
		int32(EntityType::Bold),
		int32(EntityType::Blockquote),
		&FormatTimestamp);
	const auto marked = WiredGram::FromArchiveText(formatted);
	if (marked.text.isEmpty()) {
		return;
	}
	const auto payloadTags = TextWithTags{
		.text = marked.text,
		.tags = TextUtilities::ConvertEntitiesToTextTags(marked.entities),
	};
	const auto show = controller()->uiShow();
	const auto weakController = base::make_weak(controller());
	const auto box = std::make_shared<base::weak_qptr<Ui::BoxContent>>();
	const auto sending = std::make_shared<bool>(false);
	const auto weakSelf = base::make_weak(this);

	auto copyCallback = [=, plain = marked.text] {
		if (const auto clipboard = QGuiApplication::clipboard()) {
			clipboard->setText(plain);
		}
		show->showToast(tr::lng_text_copied(tr::now));
	};
	auto countMessagesCallback = [](const TextWithTags &) {
		return 1;
	};
	auto submitCallback = [=](
			std::vector<not_null<Data::Thread*>> &&result,
			Fn<bool()> checkPaid,
			TextWithTags &&comment,
			Api::SendOptions options,
			Data::ForwardOptions) {
		if (*sending || result.empty()) {
			return;
		}
		if (const auto strongController = weakController.get()) {
			if (strongController->showFrozenError()) {
				return;
			}
		}
		auto combined = payloadTags;
		if (!comment.text.isEmpty()) {
			combined.text += u"\n\n"_q;
			const auto shift = int(combined.text.size());
			combined.text += comment.text;
			for (auto tag : comment.tags) {
				tag.offset += shift;
				combined.tags.push_back(std::move(tag));
			}
		}
		const auto error = GetErrorForSending(
			result,
			{ .text = &combined });
		if (error.error) {
			if (const auto weak = *box) {
				weak->getDelegate()->show(
					MakeSendErrorBox(error, result.size() > 1));
			}
			return;
		} else if (!checkPaid()) {
			return;
		}

		*sending = true;
		auto &api = show->session().api();
		for (const auto &thread : result) {
			auto message = Api::MessageToSend(
				Api::SendAction(thread, options));
			message.textWithTags = combined;
			message.action.clearDraft = false;
			api.sendMessage(std::move(message));
		}
		if (*box) {
			(*box)->closeBox();
		}
		if (const auto strong = weakSelf.get()) {
			strong->clearSelection();
		}
		show->showToast(tr::lng_share_done(tr::now));
	};
	auto filterCallback = [](not_null<Data::Thread*> thread) {
		if (const auto user = thread->peer()->asUser()) {
			if (user->canSendIgnoreMoneyRestrictions()) {
				return true;
			}
		}
		return Data::CanSend(thread, ChatRestriction::SendOther);
	};
	*box = show->show(
		Box<ShareBox>(ShareBox::Descriptor{
			.session = &show->session(),
			.copyCallback = std::move(copyCallback),
			.countMessagesCallback = std::move(countMessagesCallback),
			.submitCallback = std::move(submitCallback),
			.filterCallback = std::move(filterCallback),
			.moneyRestrictionError = ShareMessageMoneyRestrictionError(),
		}),
		Ui::LayerOption::KeepOther,
		anim::type::normal);
}

void DeletedArchiveWidget::confirmDeleteMessages(std::vector<MsgId> msgIds) {
	if (msgIds.empty()) {
		return;
	}
	const auto count = int(msgIds.size());
	const auto text = (count == 1)
		? tr::lng_wiredgram_delete_archived_sure_this(tr::now)
		: tr::lng_wiredgram_delete_archived_sure(
			tr::now,
			lt_count,
			count);
	const auto peer = _peer;
	const auto weakSelf = base::make_weak(this);
	controller()->show(Ui::MakeConfirmBox({
		.text = text,
		.confirmed = [=, ids = std::move(msgIds)](Fn<void()> close) {
			WiredGram::EraseArchivedMessages(&peer->session(), peer, ids);
			if (const auto strong = weakSelf.get()) {
				for (const auto id : ids) {
					strong->_selectedIds.erase(id.bare);
				}
				strong->rebuildList();
			}
			close();
		},
		.confirmText = tr::lng_box_delete(),
		.confirmStyle = &st::attentionBoxButton,
	}));
}

void DeletedArchiveWidget::rebuildList() {
	auto &archive = session().wiredgramDeletedArchive();
	const auto topicFilter = _topicRootId
		? std::optional<int64>(_topicRootId.bare)
		: std::nullopt;
	const auto listed = archive.searchArchivedMessages(
		_peer->id.value,
		_searchQuery,
		topicFilter,
		int64(base::unixtime::now()),
		kMaxViewerMessages,
		true);
	_visibleMessages = listed
		? listed.value
		: std::vector<WiredGram::ArchivedDeletedMessage>();

	auto visibleIdSet = std::unordered_set<int64>();
	visibleIdSet.reserve(_visibleMessages.size());
	for (const auto &msg : _visibleMessages) {
		visibleIdSet.insert(msg.meta.msgId);
	}
	for (auto it = _selectedIds.begin(); it != _selectedIds.end();) {
		if (!visibleIdSet.contains(*it)) {
			it = _selectedIds.erase(it);
		} else {
			++it;
		}
	}

	const auto countText = tr::lng_wiredgram_view_deleted_count(
		tr::now,
		lt_count,
		int(_visibleMessages.size()));
	auto subtitleParts = QStringList();
	if (!_peerName.isEmpty()) {
		subtitleParts.push_back(_peerName);
	}
	if (!_topicTitle.isEmpty()) {
		subtitleParts.push_back(_topicTitle);
	}
	subtitleParts.push_back(countText);
	_fixedBar->setSubtitle(subtitleParts.join(u" · "_q));

	auto container = object_ptr<Ui::VerticalLayout>(_scroll);
	const auto raw = container.data();
	raw->add(object_ptr<Ui::FixedHeightWidget>(
		raw,
		st::historyDeletedArchiveListTopSkip));

	const auto allowsForwarding = _peer->allowsForwarding();
	for (const auto &msg : _visibleMessages) {
		const auto msgId = msg.meta.msgId;
		const auto isSelected = _selectedIds.contains(msgId);
		raw->add(object_ptr<DeletedMessageCard>(
			raw,
			controller(),
			msg,
			isSelected,
			allowsForwarding,
			DeletedMessageCard::Callbacks{
				.onSelectionChanged = [=](bool checked) {
					setItemSelected(msgId, checked);
				},
				.onCopy = [=] {
					copyMessages({ msg });
				},
				.onForward = [=] {
					forwardMessages({ msg });
				},
				.onDelete = [=] {
					confirmDeleteMessages({ MsgId(msgId) });
				},
			}));
	}

	if (_visibleMessages.empty()) {
		const auto emptyText = _searchQuery.trimmed().isEmpty()
			? tr::lng_wiredgram_view_deleted_empty(tr::now)
			: tr::lng_wiredgram_view_deleted_empty_search(tr::now);
		raw->add(
			object_ptr<Ui::FlatLabel>(
				raw,
				emptyText,
				st::defaultSubTextLabel),
			st::historyDeletedArchiveEmptyPadding,
			style::al_top);
	}

	raw->add(object_ptr<Ui::FixedHeightWidget>(
		raw,
		st::historyDeletedArchiveListBottomSkip));

	_content = _scroll->setOwnedWidget(std::move(container));
	if (width() > 0) {
		_content->resizeToWidth(width());
	}
	updateSelectionBar();
}

} // namespace HistoryView
