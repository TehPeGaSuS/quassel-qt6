/***************************************************************************
 *   Copyright (C) 2005-2026 by the Quassel Project                        *
 *   devel@quassel-irc.org                                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) version 3.                                           *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.         *
 ***************************************************************************/

#include "historysearchdlg.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "buffermodel.h"
#include "client.h"
#include "clientbacklogmanager.h"
#include "network.h"
#include "util.h"

namespace {
constexpr int PageSize = 100;
enum Scope
{
    ThisChat,
    ThisNetwork,
    Everywhere
};
}  // namespace

HistorySearchDlg::HistorySearchDlg(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Search History"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    resize(820, 520);

    auto* layout = new QVBoxLayout(this);
    auto* row = new QHBoxLayout;
    _text = new QLineEdit(this);
    _text->setPlaceholderText(tr("Words to find in messages"));
    _text->setClearButtonEnabled(true);
    _scope = new QComboBox(this);
    _searchButton = new QPushButton(tr("Search"), this);
    _searchButton->setDefault(true);
    row->addWidget(_text, 1);
    row->addWidget(_scope);
    row->addWidget(_searchButton);
    layout->addLayout(row);

    _results = new QTreeWidget(this);
    _results->setHeaderLabels({tr("Time"), tr("Chat"), tr("Nick"), tr("Message")});
    _results->setRootIsDecorated(false);
    _results->setUniformRowHeights(true);
    _results->setAlternatingRowColors(true);
    _results->header()->setStretchLastSection(true);
    layout->addWidget(_results, 1);

    auto* bottom = new QHBoxLayout;
    _status = new QLabel(this);
    _moreButton = new QPushButton(tr("Load Older Matches"), this);
    _moreButton->setEnabled(false);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    bottom->addWidget(_status, 1);
    bottom->addWidget(_moreButton);
    bottom->addWidget(close);
    layout->addLayout(bottom);

    connect(_searchButton, &QPushButton::clicked, this, &HistorySearchDlg::search);
    connect(_text, &QLineEdit::returnPressed, this, &HistorySearchDlg::search);
    connect(_moreButton, &QPushButton::clicked, this, &HistorySearchDlg::loadMore);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(_results, &QTreeWidget::itemActivated, this, &HistorySearchDlg::openResult);
    connect(Client::backlogManager(), &ClientBacklogManager::searchResults, this, &HistorySearchDlg::resultsReceived);

    setCurrentBuffer({});
}

void HistorySearchDlg::setCurrentBuffer(const BufferInfo& current)
{
    _current = current;
    const int previous = _scope->currentIndex();
    _scope->clear();
    const bool isChat = current.isValid() && current.type() != BufferInfo::StatusBuffer;
    const Network* net = current.isValid() ? Client::network(current.networkId()) : nullptr;
    _scope->addItem(isChat ? tr("In %1").arg(current.bufferName()) : tr("In this chat"), ThisChat);
    _scope->addItem(net ? tr("On %1").arg(net->networkName()) : tr("On this network"), ThisNetwork);
    _scope->addItem(tr("Everywhere"), Everywhere);
    if (!isChat)
        _scope->setItemData(0, false, Qt::UserRole - 1);  // disabled
    if (!net)
        _scope->setItemData(1, false, Qt::UserRole - 1);
    int index = previous >= 0 ? previous : (isChat ? ThisChat : Everywhere);
    if ((index == ThisChat && !isChat) || (index == ThisNetwork && !net))
        index = Everywhere;
    _scope->setCurrentIndex(index);
    _text->setFocus();
}

void HistorySearchDlg::search()
{
    const QString text = _text->text().trimmed();
    if (text.size() < 2) {
        _status->setText(tr("Type at least two characters."));
        return;
    }
    _results->clear();
    _count = 0;
    _oldest = {};
    _queryText = text;
    _queryBuffer = {};
    _queryNetwork = {};
    switch (_scope->currentData().toInt()) {
    case ThisChat:
        _queryBuffer = _current.bufferId();
        break;
    case ThisNetwork:
        _queryNetwork = _current.networkId();
        break;
    default:
        break;
    }
    request({});
}

void HistorySearchDlg::loadMore()
{
    if (!_queryText.isEmpty() && _oldest.isValid())
        request(_oldest);
}

void HistorySearchDlg::request(MsgId before)
{
    _waiting = true;
    _searchButton->setEnabled(false);
    _moreButton->setEnabled(false);
    _status->setText(tr("Searching…"));
    Client::backlogManager()->requestSearch(_queryText, _queryBuffer, _queryNetwork, before, PageSize);
}

void HistorySearchDlg::resultsReceived(const QString& text, BufferId bufferId, NetworkId networkId, MsgId, const QList<Message>& messages)
{
    if (!_waiting || text.trimmed() != _queryText || bufferId != _queryBuffer || networkId != _queryNetwork)
        return;  // an older search
    _waiting = false;
    _searchButton->setEnabled(true);

    const QLocale locale;
    for (const Message& msg : messages) {
        auto* item = new QTreeWidgetItem(_results);
        item->setText(0, locale.toString(msg.timestamp().toLocalTime(), QLocale::ShortFormat));
        item->setText(1, msg.bufferInfo().bufferName());
        item->setText(2, nickFromMask(msg.sender()));
        const QString content = stripFormatCodes(msg.contents()).simplified();
        item->setText(3, content);
        item->setToolTip(3, content);
        item->setData(0, Qt::UserRole, QVariant::fromValue(msg.bufferInfo().bufferId()));
        if (!_oldest.isValid() || msg.msgId() < _oldest)
            _oldest = msg.msgId();
    }
    if (_count == 0 && !messages.isEmpty())
        for (int c = 0; c < 3; ++c)
            _results->resizeColumnToContents(c);
    _count += messages.size();

    const bool more = messages.size() >= PageSize;
    _moreButton->setEnabled(more);
    if (_count == 0)
        _status->setText(tr("No matches."));
    else
        _status->setText(more ? tr("%n match(es) so far, newest first.", "", _count) : tr("%n match(es).", "", _count));
}

void HistorySearchDlg::openResult(QTreeWidgetItem* item)
{
    const BufferId bufferId = item->data(0, Qt::UserRole).value<BufferId>();
    if (!bufferId.isValid())
        return;
    Client::bufferModel()->switchToBuffer(bufferId);
    if (parentWidget()) {
        parentWidget()->raise();
        parentWidget()->activateWindow();
    }
}
