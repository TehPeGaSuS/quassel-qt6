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

#pragma once

#include <QDialog>

#include "bufferinfo.h"
#include "message.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

//! Search the whole history stored on the core (needs a core with Feature::HistorySearch)
class HistorySearchDlg : public QDialog
{
    Q_OBJECT

public:
    explicit HistorySearchDlg(QWidget* parent = nullptr);

    //! Preselects "this chat" / "this network" for \p current
    void setCurrentBuffer(const BufferInfo& current);

private:
    void search();
    void loadMore();
    void request(MsgId before);
    void resultsReceived(const QString& text, BufferId bufferId, NetworkId networkId, MsgId before, const QList<Message>& messages);
    void openResult(QTreeWidgetItem* item);

    QLineEdit* _text;
    QComboBox* _scope;
    QPushButton* _searchButton;
    QPushButton* _moreButton;
    QTreeWidget* _results;
    QLabel* _status;

    BufferInfo _current;
    // The request in flight / last one, to match replies and page further
    QString _queryText;
    BufferId _queryBuffer;
    NetworkId _queryNetwork;
    MsgId _oldest;
    bool _waiting{false};
    int _count{0};
};
