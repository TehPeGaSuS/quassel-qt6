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

#include "settingspage.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QWidget;
class FileUploader;

//! Interface → File Upload: which file host gets pasted/dropped files
class FileUploadSettingsPage : public SettingsPage
{
    Q_OBJECT

public:
    explicit FileUploadSettingsPage(QWidget* parent = nullptr);

    bool hasDefaults() const override { return true; }

public slots:
    void save() override;
    void load() override;
    void defaults() override;

private:
    void widgetChanged();
    void updateCustomVisibility();
    void testUpload();

    QComboBox* _service;
    QWidget* _customBox;
    QLineEdit* _url;
    QLineEdit* _field;
    QPlainTextEdit* _fields;
    QPlainTextEdit* _headers;
    QLineEdit* _jsonPath;
    QCheckBox* _ask;
    QPushButton* _testButton;
    QLabel* _testResult;
    FileUploader* _tester{nullptr};
};
