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

#include "fileuploadsettingspage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "fileuploader.h"
#include "qtuisettings.h"

FileUploadSettingsPage::FileUploadSettingsPage(QWidget* parent)
    : SettingsPage(tr("Interface"), tr("File Upload"), parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Files you drop on the input line, paste, or pick with the upload button are sent to this "
                                "file host, and the link is put in the input line. The host can see and keep the file: "
                                "only upload what you would post publicly."),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* form = new QFormLayout;
    _service = new QComboBox(this);
    _service->addItem(tr("Off (no uploads)"), QString());
    for (const FileUploader::Service& service : FileUploader::presets())
        _service->addItem(service.name, service.id);
    form->addRow(tr("File host:"), _service);
    layout->addLayout(form);

    _customBox = new QWidget(this);
    auto* custom = new QFormLayout(_customBox);
    custom->setContentsMargins(0, 0, 0, 0);
    _url = new QLineEdit(_customBox);
    _url->setPlaceholderText("https://files.example.org/");
    custom->addRow(tr("Upload URL:"), _url);
    _field = new QLineEdit(_customBox);
    _field->setPlaceholderText("file");
    custom->addRow(tr("File field name:"), _field);
    _fields = new QPlainTextEdit(_customBox);
    _fields->setPlaceholderText(tr("One per line, e.g. expires=24h"));
    _fields->setMaximumHeight(70);
    custom->addRow(tr("Extra form fields:"), _fields);
    _headers = new QPlainTextEdit(_customBox);
    _headers->setPlaceholderText(tr("One per line, e.g. Authorization: Bearer abc123"));
    _headers->setMaximumHeight(70);
    custom->addRow(tr("Extra headers:"), _headers);
    _jsonPath = new QLineEdit(_customBox);
    _jsonPath->setPlaceholderText(tr("Empty if the reply is just the link; e.g. files.0.url for JSON"));
    custom->addRow(tr("Link in JSON reply:"), _jsonPath);
    auto* hint = new QLabel(tr("Works with any host that accepts <tt>curl -F file=@picture.png https://host/</tt>. "
                                    "To host your own, <a href=\"https://github.com/Rouji/single_php_filehost\">single_php_filehost</a> "
                                    "works with the defaults."), _customBox);
    hint->setWordWrap(true);
    hint->setOpenExternalLinks(true);
    custom->addRow(QString(), hint);
    layout->addWidget(_customBox);

    _ask = new QCheckBox(tr("Ask before uploading pasted or dropped files"), this);
    layout->addWidget(_ask);

    auto* testRow = new QHBoxLayout;
    _testButton = new QPushButton(tr("Test with a small text file"), this);
    _testResult = new QLabel(this);
    _testResult->setTextInteractionFlags(Qt::TextBrowserInteraction);
    _testResult->setOpenExternalLinks(true);
    _testResult->setWordWrap(true);
    testRow->addWidget(_testButton);
    testRow->addWidget(_testResult, 1);
    layout->addLayout(testRow);
    layout->addStretch();

    connect(_service, &QComboBox::currentIndexChanged, this, [this]() {
        updateCustomVisibility();
        widgetChanged();
    });
    for (QLineEdit* edit : {_url, _field, _jsonPath})
        connect(edit, &QLineEdit::textChanged, this, &FileUploadSettingsPage::widgetChanged);
    for (QPlainTextEdit* edit : {_fields, _headers})
        connect(edit, &QPlainTextEdit::textChanged, this, &FileUploadSettingsPage::widgetChanged);
    connect(_ask, &QCheckBox::toggled, this, &FileUploadSettingsPage::widgetChanged);
    connect(_testButton, &QPushButton::clicked, this, &FileUploadSettingsPage::testUpload);
}

void FileUploadSettingsPage::updateCustomVisibility()
{
    _customBox->setVisible(_service->currentData().toString() == "custom");
    _testButton->setEnabled(!_service->currentData().toString().isEmpty());
}

void FileUploadSettingsPage::widgetChanged()
{
    setChangedState(true);
}

void FileUploadSettingsPage::load()
{
    QtUiSettings s("FileUpload");
    const int index = _service->findData(s.value("Service", QString()).toString());
    _service->setCurrentIndex(index < 0 ? 0 : index);
    _url->setText(s.value("CustomUrl", QString()).toString());
    _field->setText(s.value("CustomField", "file").toString());
    _fields->setPlainText(s.value("CustomFields", QStringList()).toStringList().join('\n'));
    _headers->setPlainText(s.value("CustomHeaders", QStringList()).toStringList().join('\n'));
    _jsonPath->setText(s.value("CustomJsonPath", QString()).toString());
    _ask->setChecked(s.value("AskBeforeUpload", true).toBool());
    updateCustomVisibility();
    _testResult->clear();
    setChangedState(false);
}

void FileUploadSettingsPage::save()
{
    auto lines = [](const QPlainTextEdit* edit) {
        QStringList list;
        for (const QString& line : edit->toPlainText().split('\n', Qt::SkipEmptyParts))
            if (!line.trimmed().isEmpty())
                list << line.trimmed();
        return list;
    };
    QtUiSettings s("FileUpload");
    s.setValue("Service", _service->currentData().toString());
    s.setValue("CustomUrl", _url->text().trimmed());
    s.setValue("CustomField", _field->text().trimmed());
    s.setValue("CustomFields", lines(_fields));
    s.setValue("CustomHeaders", lines(_headers));
    s.setValue("CustomJsonPath", _jsonPath->text().trimmed());
    s.setValue("AskBeforeUpload", _ask->isChecked());
    setChangedState(false);
}

void FileUploadSettingsPage::defaults()
{
    _service->setCurrentIndex(0);
    _url->clear();
    _field->setText("file");
    _fields->clear();
    _headers->clear();
    _jsonPath->clear();
    _ask->setChecked(true);
    updateCustomVisibility();
    widgetChanged();
}

void FileUploadSettingsPage::testUpload()
{
    save();  // test what's on screen
    if (!_tester) {
        _tester = new FileUploader(this);
        connect(_tester, &FileUploader::finished, this, [this](const QString&, const QUrl& link) {
            _testResult->setText(tr("Works: <a href=\"%1\">%1</a>").arg(link.toString().toHtmlEscaped()));
            _testButton->setEnabled(true);
        });
        connect(_tester, &FileUploader::failed, this, [this](const QString&, const QString& error) {
            _testResult->setText(tr("Failed: %1").arg(error.toHtmlEscaped()));
            _testButton->setEnabled(true);
        });
    }
    _testButton->setEnabled(false);
    _testResult->setText(tr("Uploading…"));
    _tester->uploadData(QByteArrayLiteral("Quassel file upload test\n"), QStringLiteral("quassel-test.txt"), QStringLiteral("text/plain"));
}
