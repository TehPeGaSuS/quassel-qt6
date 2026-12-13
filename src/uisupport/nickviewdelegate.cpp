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

#include "nickviewdelegate.h"

#include <QApplication>
#include <QPainter>
#include <QPainterPath>

#include "networkmodel.h"

namespace {
constexpr int Gap = 5;       // between nick and badge
constexpr int PadX = 4;      // inside the badge
constexpr int PadY = 1;
}  // namespace

QString NickViewDelegate::badgeText()
{
    return tr("BOT");
}

QFont NickViewDelegate::badgeFont(const QFont& base)
{
    QFont font = base;
    font.setPointSizeF(qMax(6.0, base.pointSizeF() * 0.75));
    font.setBold(true);
    return font;
}

void NickViewDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    QStyledItemDelegate::paint(painter, option, index);
    if (index.column() != 0 || !index.data(NetworkModel::UserBotRole).toBool())
        return;

    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QWidget* widget = opt.widget;
    QStyle* style = widget ? widget->style() : QApplication::style();
    const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);

    const QFont font = badgeFont(opt.font);
    const QFontMetrics fm(font);
    const int nickWidth = opt.fontMetrics.horizontalAdvance(opt.text) + 2;  // + text margin
    const int w = fm.horizontalAdvance(badgeText()) + 2 * PadX;
    const int h = fm.height() + 2 * PadY;
    const int x = textRect.left() + nickWidth + Gap;
    if (x + w > textRect.right())
        return;  // no room: the tooltip still says it's a bot
    const QRect badge(x, textRect.top() + (textRect.height() - h) / 2, w, h);

    const bool selected = opt.state & QStyle::State_Selected;
    QColor fg = opt.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
    QColor bg = fg;
    bg.setAlphaF(0.15);
    fg.setAlphaF(0.85);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.addRoundedRect(QRectF(badge).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    painter->fillPath(path, bg);
    painter->setFont(font);
    painter->setPen(fg);
    painter->drawText(badge, Qt::AlignCenter, badgeText());
    painter->restore();
}

QSize NickViewDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    if (index.column() == 0 && index.data(NetworkModel::UserBotRole).toBool())
        size.rwidth() += Gap + QFontMetrics(badgeFont(option.font)).horizontalAdvance(badgeText()) + 2 * PadX;
    return size;
}
