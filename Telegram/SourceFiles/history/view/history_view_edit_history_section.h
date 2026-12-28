/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"
#include "window/section_memento.h"
#include "window/section_widget.h"

#include <memory>

class PeerData;

namespace Ui {
class ChatTheme;
class PlainShadow;
class RpWidget;
class ScrollArea;
class VerticalLayout;
} // namespace Ui

namespace HistoryView {

class EditHistoryMemento;

class EditHistoryWidget final : public Window::SectionWidget {
public:
	EditHistoryWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		MsgId msgId);
	~EditHistoryWidget();

	[[nodiscard]] not_null<PeerData*> peer() const;
	[[nodiscard]] MsgId msgId() const;
	Dialogs::RowDescriptor activeChat() const override;

	bool hasTopBarShadow() const override {
		return true;
	}

	QPixmap grabForShowAnimation(
		const Window::SectionSlideParams &params) override;

	bool showInternal(
		not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) override;
	std::shared_ptr<Window::SectionMemento> createMemento() override;
	auto createIdentityMemento()
	-> std::shared_ptr<Window::SectionMemento> override;

	void setInternalState(
		const QRect &geometry,
		not_null<EditHistoryMemento*> memento);

	bool floatPlayerHandleWheelEvent(QEvent *e) override;
	QRect floatPlayerAvailableRect() override;

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;

	void showAnimatedHook(
		const Window::SectionSlideParams &params) override;
	void showFinishedHook() override;
	void doSetInnerFocus() override;

private:
	class FixedBar;

	void rebuildList();
	void updateAdaptiveLayout();
	void setupShortcuts();
	void applySearch(const QString &query);

	const not_null<PeerData*> _peer;
	const MsgId _msgId = 0;
	std::shared_ptr<Ui::ChatTheme> _theme;
	object_ptr<FixedBar> _fixedBar;
	object_ptr<Ui::PlainShadow> _fixedBarShadow;
	object_ptr<Ui::ScrollArea> _scroll;
	QPointer<Ui::VerticalLayout> _content;
	QString _searchQuery;
	QString _peerName;

};

class EditHistoryMemento final : public Window::SectionMemento {
public:
	EditHistoryMemento(not_null<PeerData*> peer, MsgId msgId);

	object_ptr<Window::SectionWidget> createWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Window::Column column,
		const QRect &geometry) override;

	[[nodiscard]] not_null<PeerData*> peer() const {
		return _peer;
	}
	[[nodiscard]] MsgId msgId() const {
		return _msgId;
	}
	void setScrollTop(int scrollTop) {
		_scrollTop = scrollTop;
	}
	[[nodiscard]] int scrollTop() const {
		return _scrollTop;
	}
	void setSearchQuery(QString query) {
		_searchQuery = std::move(query);
	}
	[[nodiscard]] QString searchQuery() const {
		return _searchQuery;
	}

private:
	const not_null<PeerData*> _peer;
	const MsgId _msgId = 0;
	int _scrollTop = 0;
	QString _searchQuery;

};

} // namespace HistoryView
