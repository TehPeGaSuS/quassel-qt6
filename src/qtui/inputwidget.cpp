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

#include "inputwidget.h"

#include <QBuffer>
#include <QCheckBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QStandardPaths>
#include <QToolButton>
#include <QPixmap>
#include <QRect>

#include "action.h"
#include "actioncollection.h"
#include "bufferview.h"
#include "client.h"
#include "fileuploader.h"
#include "icon.h"
#include "ircuser.h"
#include "networkmodel.h"
#include "qtui.h"
#include "qtuisettings.h"
#include "tabcompleter.h"
#include "typingtracker.h"
#include "util.h"

const int leftMargin = 3;

InputWidget::InputWidget(QWidget* parent)
    : AbstractItemView(parent)
    , _networkId(0)
{
    ui.setupUi(this);
    connect(ui.ownNick, &QComboBox::textActivated, this, &InputWidget::changeNick);

    layout()->setAlignment(ui.ownNick, Qt::AlignBottom);
    layout()->setAlignment(ui.inputEdit, Qt::AlignBottom);
    layout()->setAlignment(ui.showStyleButton, Qt::AlignBottom);
    layout()->setAlignment(ui.styleFrame, Qt::AlignBottom);

    setStyleOptionsExpanded(false);

    setFocusProxy(ui.inputEdit);
    ui.ownNick->setFocusProxy(ui.inputEdit);

    ui.ownNick->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    ui.ownNick->installEventFilter(new MouseWheelFilter(this));
    ui.inputEdit->installEventFilter(this);

    ui.inputEdit->setMinHeight(1);
    ui.inputEdit->setMaxHeight(5);
    ui.inputEdit->setMode(MultiLineEdit::MultiLine);
    ui.inputEdit->setPasteProtectionEnabled(true);

    ui.boldButton->setIcon(icon::get("format-text-bold"));
    ui.italicButton->setIcon(icon::get("format-text-italic"));
    ui.underlineButton->setIcon(icon::get("format-text-underline"));
    ui.strikethroughButton->setIcon(icon::get("format-text-strikethrough"));
    ui.clearButton->setIcon(icon::get("edit-clear"));
    ui.encryptionIconLabel->hide();

    _colorMenu = new QMenu();
    _colorFillMenu = new QMenu();

    QStringList names;
    names << tr("White") << tr("Black") << tr("Dark blue") << tr("Dark green") << tr("Red") << tr("Dark red") << tr("Dark magenta")
          << tr("Orange") << tr("Yellow") << tr("Green") << tr("Dark cyan") << tr("Cyan") << tr("Blue") << tr("Magenta") << tr("Dark gray")
          << tr("Light gray");

    QPixmap pix(16, 16);
    for (int i = 0; i < inputLine()->mircColorMap().count(); i++) {
        pix.fill(inputLine()->mircColorMap().values()[i]);
        _colorMenu->addAction(pix, names[i])->setData(inputLine()->mircColorMap().keys()[i]);
        _colorFillMenu->addAction(pix, names[i])->setData(inputLine()->mircColorMap().keys()[i]);
    }

    pix.fill(Qt::transparent);
    _colorMenu->addAction(pix, tr("Clear Color"))->setData("");
    _colorFillMenu->addAction(pix, tr("Clear Color"))->setData("");

    ui.textcolorButton->setMenu(_colorMenu);
    // Set the default action to clear color (last added action)
    ui.textcolorButton->setDefaultAction(_colorMenu->actions().last());
    connect(_colorMenu, &QMenu::triggered, this, &InputWidget::colorChosen);

    ui.highlightcolorButton->setMenu(_colorFillMenu);
    // Set the default action to clear fill color (last added action)
    ui.highlightcolorButton->setDefaultAction(_colorFillMenu->actions().last());
    connect(_colorFillMenu, &QMenu::triggered, this, &InputWidget::colorHighlightChosen);

    // Needs to be done after adding the menu, otherwise the icon mysteriously vanishes until clicked
    ui.textcolorButton->setIcon(icon::get("format-text-color"));
    ui.highlightcolorButton->setIcon(icon::get("format-fill-color"));

    // Show/hide style button
    connect(ui.showStyleButton, &QAbstractButton::toggled, this, &InputWidget::setStyleOptionsExpanded);

    // Clear formatting button
    connect(ui.clearButton, &QAbstractButton::clicked, this, &InputWidget::clearFormat);

    new TabCompleter(ui.inputEdit);

    UiStyleSettings fs("Fonts");
    fs.notify("UseCustomInputWidgetFont", this, &InputWidget::setUseCustomFont);
    fs.notify("InputWidget", this, &InputWidget::setCustomFont);
    if (fs.value("UseCustomInputWidgetFont", false).toBool())
        setCustomFont(fs.value("InputWidget", QFont()));

    UiSettings s("InputWidget");
    s.initAndNotify("EnableEmacsMode", this, &InputWidget::setEnableEmacsMode, false);
    s.initAndNotify("ShowNickSelector", this, &InputWidget::setShowNickSelector, true);
    s.initAndNotify("ShowStyleButtons", this, &InputWidget::setShowStyleButtons, true);
    s.initAndNotify("EnablePerChatHistory", this, &InputWidget::setEnablePerChatHistory, true);
    s.initAndNotify("MaxNumLines", this, &InputWidget::setMaxLines, 5);
    s.initAndNotify("EnableScrollBars", this, &InputWidget::setScrollBarsEnabled, true);
    s.initAndNotify("EnableLineWrap", this, &InputWidget::setLineWrapEnabled, true);
    s.initAndNotify("EnableMultiLine", this, &InputWidget::setMultiLineEnabled, true);

    ActionCollection* coll = QtUi::actionCollection();
    coll->addAction("FocusInputLine",
                    new Action{tr("Focus Input Line"), coll, this, selectOverload<>(&QWidget::setFocus), QKeySequence(Qt::CTRL | Qt::Key_L)});

    connect(inputLine(),
            &MultiLineEdit::textEntered,
            this,
            &InputWidget::onTextEntered,
            Qt::QueuedConnection);  // make sure the line is already reset, bug #984
    connect(inputLine(), &QTextEdit::currentCharFormatChanged, this, &InputWidget::currentCharFormatChanged);

    // Status line above the input: who is typing, upload progress
    _statusLine = new QLabel(ui.inputFrame);
    _statusLine->setObjectName("inputStatusLine");
    _statusLine->setTextFormat(Qt::PlainText);
    QFont small = _statusLine->font();
    small.setPointSizeF(small.pointSizeF() * 0.9);
    small.setItalic(true);
    _statusLine->setFont(small);
    _statusLine->setContentsMargins(4, 0, 4, 1);
    _statusLine->hide();
    ui.inputFrameLayout->insertWidget(0, _statusLine);

    // Typing notifications
    s.initAndNotify("SendTypingNotifications", this, &InputWidget::setSendTyping, true);
    s.initAndNotify("ShowTypingNotifications", this, &InputWidget::setShowTyping, true);
    _typingIdleTimer.setSingleShot(true);
    connect(&_typingIdleTimer, &QTimer::timeout, this, &InputWidget::typingIdle);
    connect(inputLine(), &QTextEdit::textChanged, this, &InputWidget::onInputTextChanged);
    connect(Client::typingTracker(), &TypingTracker::changed, this, &InputWidget::typingChanged);

    // File uploads: button, paste and drop
    _uploadButton = new QToolButton(ui.controlsFrame);
    _uploadButton->setAutoRaise(true);
    _uploadButton->setIcon(icon::get({"mail-attachment", "document-send", "document-open"}));
    connect(_uploadButton, &QToolButton::clicked, this, &InputWidget::chooseFilesToUpload);
    ui.controlsFrameLayout->addWidget(_uploadButton, 0, Qt::AlignBottom);
    _uploadStatusTimer.setSingleShot(true);
    connect(&_uploadStatusTimer, &QTimer::timeout, this, [this]() { setUploadStatus({}); });
    inputLine()->setFileHandlingEnabled(true);
    connect(inputLine(), &MultiLineEdit::filesPasted, this, &InputWidget::uploadFiles);
    connect(inputLine(), &MultiLineEdit::imagePasted, this, &InputWidget::uploadImage);
    QtUiSettings("FileUpload").notify("Service", this, &InputWidget::updateUploadButton);
    QtUiSettings("FileUpload").notify("CustomUrl", this, &InputWidget::updateUploadButton);
    updateUploadButton();
}

// ---- Typing notifications ---------------------------------------------------------------------

void InputWidget::setSendTyping(const QVariant& v)
{
    _sendTyping = v.toBool();
    if (!_sendTyping && _typingState != "done")
        sendTyping(_typingBuffer, "done");
}

void InputWidget::setShowTyping(const QVariant& v)
{
    _showTyping = v.toBool();
    updateStatusLine();
}

void InputWidget::sendTyping(const BufferInfo& bufferInfo, const QString& state)
{
    if (bufferInfo.type() != BufferInfo::ChannelBuffer && bufferInfo.type() != BufferInfo::QueryBuffer)
        return;
    if (!Client::isConnected() || !Client::isCoreFeatureEnabled(Quassel::Feature::Typing))
        return;
    if (state != "active" && _typingState == state && _typingBuffer.bufferId() == bufferInfo.bufferId())
        return;
    Client::userInput(bufferInfo, QStringLiteral("/TYPING %1").arg(state));
    _typingState = state;
    _typingBuffer = bufferInfo;
    if (state == "active")
        _lastActiveSent = QDateTime::currentMSecsSinceEpoch();
}

void InputWidget::onInputTextChanged()
{
    if (!_sendTyping || _suppressTyping)
        return;
    const BufferInfo bufferInfo = currentBufferInfo();
    const QString text = inputLine()->toPlainText();
    // Commands aren't messages (except "//text" and "/me")
    const bool command = text.startsWith('/') && !text.startsWith("//") && !text.startsWith("/me ", Qt::CaseInsensitive);
    if (text.trimmed().isEmpty() || command) {
        _typingIdleTimer.stop();
        if (_typingState != "done")
            sendTyping(_typingBuffer, "done");
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (_typingState != "active" || _typingBuffer.bufferId() != bufferInfo.bufferId() || now - _lastActiveSent >= 3000)
        sendTyping(bufferInfo, "active");
    _typingIdleTimer.start(5000);
}

void InputWidget::typingIdle()
{
    if (_typingState == "active" && !inputLine()->toPlainText().trimmed().isEmpty())
        sendTyping(_typingBuffer, "paused");
}

void InputWidget::typingChanged(NetworkId networkId, const QString& target)
{
    const BufferInfo current = currentBufferInfo();
    if (current.networkId() == networkId && current.bufferName().compare(target, Qt::CaseInsensitive) == 0)
        updateStatusLine();
}

void InputWidget::updateStatusLine()
{
    QString text = _uploadStatus;
    if (text.isEmpty() && _showTyping) {
        const BufferInfo current = currentBufferInfo();
        if (current.isValid()) {
            const QStringList nicks = Client::typingTracker()->typing(current.networkId(), current.bufferName());
            if (nicks.size() == 1)
                text = tr("%1 is typing…").arg(nicks.at(0));
            else if (nicks.size() == 2)
                text = tr("%1 and %2 are typing…").arg(nicks.at(0), nicks.at(1));
            else if (nicks.size() == 3)
                text = tr("%1, %2 and %3 are typing…").arg(nicks.at(0), nicks.at(1), nicks.at(2));
            else if (nicks.size() > 3)
                text = tr("Several people are typing…");
        }
    }
    _statusLine->setText(text);
    _statusLine->setVisible(!text.isEmpty());
}

// ---- File uploads -----------------------------------------------------------------------------

void InputWidget::updateUploadButton(const QVariant&)
{
    const bool configured = FileUploader::isConfigured();
    _uploadButton->setVisible(configured);
    if (configured) {
        const FileUploader::Service service = FileUploader::configuredService();
        const QString host = service.id == "custom" ? service.url.host() : service.name;
        _uploadButton->setToolTip(_uploader && _uploader->isBusy() ? tr("Cancel the upload") : tr("Upload a file to %1").arg(host));
    }
}

void InputWidget::setUploadStatus(const QString& text, int clearAfterMs)
{
    _uploadStatus = text;
    if (clearAfterMs > 0)
        _uploadStatusTimer.start(clearAfterMs);
    else
        _uploadStatusTimer.stop();
    updateStatusLine();
}

bool InputWidget::confirmUpload(const QString& what)
{
    if (!FileUploader::askBeforeUpload())
        return true;
    const FileUploader::Service service = FileUploader::configuredService();
    const QString host = service.id == "custom" ? service.url.host() : service.name;
    QMessageBox box(QMessageBox::Question,
                    tr("Upload"),
                    tr("Upload %1 to %2?").arg(what, host),
                    QMessageBox::Yes | QMessageBox::No,
                    this);
    box.setInformativeText(tr("Anyone with the link can see it, and the host keeps a copy."));
    auto* dontAsk = new QCheckBox(tr("Don't ask again"), &box);
    box.setCheckBox(dontAsk);
    box.setDefaultButton(QMessageBox::Yes);
    if (box.exec() != QMessageBox::Yes)
        return false;
    if (dontAsk->isChecked())
        FileUploader::setAskBeforeUpload(false);
    return true;
}

void InputWidget::chooseFilesToUpload()
{
    if (_uploader && _uploader->isBusy()) {
        _uploadQueue.clear();
        _uploader->cancel();
        return;
    }
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Upload Files"),
                                                            QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    if (paths.isEmpty())
        return;
    for (const QString& path : paths)
        _uploadQueue.append(PendingUpload{path, {}, {}});
    uploadNext();  // picked on purpose: no extra confirmation
}

void InputWidget::uploadFiles(const QStringList& paths)
{
    if (!FileUploader::isConfigured()) {
        // No file host: behave like before and insert the paths
        inputLine()->insertPlainText(paths.join(' '));
        return;
    }
    const QString what = paths.size() == 1 ? QFileInfo(paths.at(0)).fileName() : tr("%n file(s)", "", paths.size());
    if (!confirmUpload(what))
        return;
    for (const QString& path : paths)
        _uploadQueue.append(PendingUpload{path, {}, {}});
    uploadNext();
}

void InputWidget::uploadImage(const QImage& image)
{
    if (!FileUploader::isConfigured()) {
        setUploadStatus(tr("Set up a file host in Settings → Interface → File Upload to paste images"), 8000);
        return;
    }
    if (!confirmUpload(tr("the pasted image")))
        return;
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    _uploadQueue.append({{}, png, QStringLiteral("image-%1.png").arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"))});
    uploadNext();
}

void InputWidget::uploadNext()
{
    if (!_uploader) {
        _uploader = new FileUploader(this);
        connect(_uploader, &FileUploader::progress, this, [this](const QString& name, qint64 sent, qint64 total) {
            const int percent = total > 0 ? int(sent * 100 / total) : 0;
            setUploadStatus(tr("Uploading %1… %2%").arg(name).arg(percent));
        });
        connect(_uploader, &FileUploader::finished, this, [this](const QString&, const QUrl& link) {
            QTextCursor cursor = inputLine()->textCursor();
            const QString before = inputLine()->toPlainText().left(cursor.position());
            const QString sep = before.isEmpty() || before.endsWith(' ') ? QString() : QStringLiteral(" ");
            inputLine()->insertPlainText(sep + link.toString() + ' ');
            setUploadStatus({});
            updateUploadButton();
            uploadNext();
        });
        connect(_uploader, &FileUploader::failed, this, [this](const QString& name, const QString& error) {
            updateUploadButton();
            if (error == tr("Cancelled")) {
                setUploadStatus(tr("Upload of %1 cancelled").arg(name), 4000);
            }
            else {
                setUploadStatus(QString());
                // Non-modal, so the rest of the queue goes on
                auto* box = new QMessageBox(QMessageBox::Warning, tr("Upload failed"), tr("Upload of %1 failed.").arg(name), QMessageBox::Ok, this);
                box->setInformativeText(error);
                box->setAttribute(Qt::WA_DeleteOnClose);
                box->open();
            }
            uploadNext();
        });
    }
    if (_uploader->isBusy() || _uploadQueue.isEmpty())
        return;
    const PendingUpload next = _uploadQueue.takeFirst();
    setUploadStatus(tr("Uploading %1…").arg(next.path.isEmpty() ? next.name : QFileInfo(next.path).fileName()));
    if (next.path.isEmpty())
        _uploader->uploadData(next.data, next.name, QStringLiteral("image/png"));
    else
        _uploader->uploadFile(next.path);
    updateUploadButton();
}

void InputWidget::setUseCustomFont(const QVariant& v)
{
    if (v.toBool()) {
        UiStyleSettings fs("Fonts");
        setCustomFont(fs.value("InputWidget"));
    }
    else
        setCustomFont(QFont());
}

void InputWidget::setCustomFont(const QVariant& v)
{
    QFont font = v.value<QFont>();
    if (font.family().isEmpty())
        font = QApplication::font();
    // we don't want font styles as this conflics with mirc code richtext editing
    font.setBold(false);
    font.setItalic(false);
    font.setUnderline(false);
    font.setStrikeOut(false);
    ui.inputEdit->setCustomFont(font);
}

void InputWidget::setEnableEmacsMode(const QVariant& v)
{
    ui.inputEdit->setEmacsMode(v.toBool());
}

void InputWidget::setShowNickSelector(const QVariant& v)
{
    ui.ownNick->setVisible(v.toBool());
}

void InputWidget::setShowStyleButtons(const QVariant& v)
{
    ui.showStyleButton->setVisible(v.toBool());
}

void InputWidget::setEnablePerChatHistory(const QVariant& v)
{
    _perChatHistory = v.toBool();
}

void InputWidget::setMaxLines(const QVariant& v)
{
    ui.inputEdit->setMaxHeight(v.toInt());
}

void InputWidget::setScrollBarsEnabled(const QVariant& v)
{
    ui.inputEdit->setScrollBarsEnabled(v.toBool());
}

void InputWidget::setLineWrapEnabled(const QVariant& v)
{
    ui.inputEdit->setLineWrapEnabled(v.toBool());
}

void InputWidget::setMultiLineEnabled(const QVariant& v)
{
    ui.inputEdit->setMode(v.toBool() ? MultiLineEdit::MultiLine : MultiLineEdit::SingleLine);
}

bool InputWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::KeyPress)
        return false;

    auto* keyEvent = static_cast<QKeyEvent*>(event);

    // keys from BufferView should be sent to (and focus) the input line
    auto* view = qobject_cast<BufferView*>(watched);
    if (view) {
        if (keyEvent->text().length() == 1 && !(keyEvent->modifiers() & (Qt::ControlModifier ^ Qt::AltModifier))) {  // normal key press
            QChar c = keyEvent->text().at(0);
            if (c.isLetterOrNumber() || c.isSpace() || c.isPunct() || c.isSymbol()) {
                setFocus();
                QCoreApplication::sendEvent(inputLine(), keyEvent);
                return true;
            }
        }
        return false;
    }
    else if (watched == ui.inputEdit) {
        if (keyEvent->matches(QKeySequence::Find)) {
            QAction* act = GraphicalUi::actionCollection()->action("ToggleSearchBar");
            if (act) {
                act->toggle();
                return true;
            }
        }
        return false;
    }
    return false;
}

void InputWidget::currentChanged(const QModelIndex& current, const QModelIndex& previous)
{
    BufferId currentBufferId = current.data(NetworkModel::BufferIdRole).value<BufferId>();
    BufferId previousBufferId = previous.data(NetworkModel::BufferIdRole).value<BufferId>();

    // Leaving a chat: whatever was being typed there isn't being typed any more
    if (_typingState != "done") {
        _typingIdleTimer.stop();
        sendTyping(_typingBuffer, "done");
    }

    updateStatusLine();

    if (_perChatHistory) {
        // Restoring a saved draft isn't typing
        _suppressTyping = true;
        // backup
        historyMap[previousBufferId].history = inputLine()->history();
        historyMap[previousBufferId].tempHistory = inputLine()->tempHistory();
        historyMap[previousBufferId].idx = inputLine()->idx();
        historyMap[previousBufferId].inputLine = inputLine()->html();

        // restore
        inputLine()->setHistory(historyMap[currentBufferId].history);
        inputLine()->setTempHistory(historyMap[currentBufferId].tempHistory);
        inputLine()->setIdx(historyMap[currentBufferId].idx);
        inputLine()->setHtml(historyMap[currentBufferId].inputLine);
        inputLine()->moveCursor(QTextCursor::End, QTextCursor::MoveAnchor);

        // FIXME this really should be in MultiLineEdit (and the const int on top removed)
        QTextBlockFormat format = inputLine()->textCursor().blockFormat();
        format.setLeftMargin(leftMargin);  // we want a little space between the frame and the contents
        inputLine()->textCursor().setBlockFormat(format);
        _suppressTyping = false;
    }

    NetworkId networkId = current.data(NetworkModel::NetworkIdRole).value<NetworkId>();
    if (networkId == _networkId)
        return;

    setNetwork(networkId);
    updateNickSelector();
    updateEnabledState();
}

void InputWidget::dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight)
{
    QItemSelectionRange changedArea(topLeft, bottomRight);
    if (changedArea.contains(selectionModel()->currentIndex())) {
        updateEnabledState();

        bool encrypted = false;

        auto* chan = qobject_cast<IrcChannel*>(
            Client::bufferModel()->data(selectionModel()->currentIndex(), NetworkModel::IrcChannelRole).value<QObject*>());
        if (chan)
            encrypted = chan->encrypted();

        auto* user = qobject_cast<IrcUser*>(
            Client::bufferModel()->data(selectionModel()->currentIndex(), NetworkModel::IrcUserRole).value<QObject*>());
        if (user)
            encrypted = user->encrypted();

        if (encrypted)
            ui.encryptionIconLabel->show();
        else
            ui.encryptionIconLabel->hide();
    }
}

void InputWidget::rowsAboutToBeRemoved(const QModelIndex& parent, int start, int end)
{
    NetworkId networkId;
    QModelIndex child;
    for (int row = start; row <= end; row++) {
        child = model()->index(row, 0, parent);
        if (NetworkModel::NetworkItemType != child.data(NetworkModel::ItemTypeRole).toInt())
            continue;
        networkId = child.data(NetworkModel::NetworkIdRole).value<NetworkId>();
        if (networkId == _networkId) {
            setNetwork(0);
            updateNickSelector();
            return;
        }
    }
}

void InputWidget::updateEnabledState()
{
// FIXME: Find a visualization for this that does not disable the widget!
//        Disabling kills global action shortcuts, plus users sometimes need/want to enter text
//        even in inactive channels.
#if 0
    QModelIndex currentIndex = selectionModel()->currentIndex();

    const Network *net = Client::networkModel()->networkByIndex(currentIndex);
    bool enabled = false;
    if (net) {
        // disable inputline if it's a channelbuffer we parted from or...
        enabled = (currentIndex.data(NetworkModel::ItemActiveRole).value<bool>() || (currentIndex.data(NetworkModel::BufferTypeRole).toInt() != BufferInfo::ChannelBuffer));
        // ... if we're not connected to the network at all
        enabled &= net->isConnected();
    }

    ui.inputEdit->setEnabled(enabled);
#endif
}

const Network* InputWidget::currentNetwork() const
{
    return Client::network(_networkId);
}

BufferInfo InputWidget::currentBufferInfo() const
{
    if (!selectionModel())
        return {};  // settings applied during construction, before the view has a model
    const QVariant bufferInfoData = selectionModel()->currentIndex().data(NetworkModel::BufferInfoRole);
    return bufferInfoData.value<BufferInfo>();
}

void InputWidget::applyFormatActiveColor()
{
    if (!ui.textcolorButton->defaultAction()) {
        return;
    }
    colorChosen(ui.textcolorButton->defaultAction());
}

void InputWidget::applyFormatActiveColorFill()
{
    if (!ui.highlightcolorButton->defaultAction()) {
        return;
    }
    colorHighlightChosen(ui.highlightcolorButton->defaultAction());
}

void InputWidget::toggleFormatBold()
{
    setFormatBold(!ui.boldButton->isChecked());
}

void InputWidget::toggleFormatItalic()
{
    setFormatItalic(!ui.italicButton->isChecked());
}

void InputWidget::toggleFormatUnderline()
{
    setFormatUnderline(!ui.underlineButton->isChecked());
}

void InputWidget::toggleFormatStrikethrough()
{
    setFormatStrikethrough(!ui.strikethroughButton->isChecked());
}

void InputWidget::clearFormat()
{
    // Clear all formatting for selection (not global)
    setFormatClear(false);
}

void InputWidget::setNetwork(NetworkId networkId)
{
    if (_networkId == networkId)
        return;

    const Network* previousNet = Client::network(_networkId);
    if (previousNet) {
        disconnect(previousNet, nullptr, this, nullptr);
        if (previousNet->me())
            disconnect(previousNet->me(), nullptr, this, nullptr);
    }

    _networkId = networkId;

    const Network* network = Client::network(networkId);
    if (network) {
        connect(network, &Network::identitySet, this, &InputWidget::setIdentity);
        connectMyIrcUser();
        setIdentity(network->identity());
    }
    else {
        setIdentity(0);
        _networkId = 0;
    }
}

void InputWidget::connectMyIrcUser()
{
    const Network* network = currentNetwork();
    if (network->me()) {
        connect(network->me(), &IrcUser::nickSet, this, &InputWidget::updateNickSelector);
        connect(network->me(), &IrcUser::userModesSet, this, &InputWidget::updateNickSelector);
        connect(network->me(), &IrcUser::userModesAdded, this, &InputWidget::updateNickSelector);
        connect(network->me(), &IrcUser::userModesRemoved, this, &InputWidget::updateNickSelector);
        connect(network->me(), &IrcUser::awaySet, this, &InputWidget::updateNickSelector);
        disconnect(network, &Network::myNickSet, this, &InputWidget::connectMyIrcUser);
        updateNickSelector();
    }
    else {
        connect(network, &Network::myNickSet, this, &InputWidget::connectMyIrcUser);
    }
}

void InputWidget::setIdentity(IdentityId identityId)
{
    if (_identityId == identityId)
        return;

    const Identity* previousIdentity = Client::identity(_identityId);
    if (previousIdentity)
        disconnect(previousIdentity, nullptr, this, nullptr);

    _identityId = identityId;

    const Identity* identity = Client::identity(identityId);
    if (identity) {
        connect(identity, &Identity::nicksSet, this, &InputWidget::updateNickSelector);
    }
    else {
        _identityId = 0;
    }
    updateNickSelector();
}

void InputWidget::updateNickSelector() const
{
    ui.ownNick->clear();

    const Network* net = currentNetwork();
    if (!net)
        return;

    const Identity* identity = Client::identity(net->identity());
    if (!identity) {
        qWarning() << "InputWidget::updateNickSelector(): can't find Identity for Network" << net->networkId()
                   << "IdentityId:" << net->identity();
        return;
    }

    int nickIdx;
    QStringList nicks = identity->nicks();
    if ((nickIdx = nicks.indexOf(net->myNick())) == -1) {
        nicks.prepend(net->myNick());
        nickIdx = 0;
    }

    if (nicks.isEmpty())
        return;

    IrcUser* me = net->me();
    if (me) {
        nicks[nickIdx] = net->myNick();
        if (!me->userModes().isEmpty())
            nicks[nickIdx] += QString(" (+%1)").arg(me->userModes());
    }

    ui.ownNick->addItems(nicks);

    if (me && me->isAway())
        ui.ownNick->setItemData(nickIdx, icon::get({"im-user-away", "user-away"}), Qt::DecorationRole);

    ui.ownNick->setCurrentIndex(nickIdx);
}

void InputWidget::changeNick(const QString& newNick) const
{
    const Network* net = currentNetwork();
    if (!net || net->isMyNick(newNick))
        return;

    // we reset the nick selecter as we have no confirmation yet, that this will succeed.
    // if the action succeeds it will be properly updated anyways.
    updateNickSelector();
    Client::userInput(BufferInfo::fakeStatusBuffer(net->networkId()), QString("/NICK %1").arg(newNick));
}

void InputWidget::onTextEntered(const QString& text)
{
    Client::userInput(currentBufferInfo(), text);
    // The message itself ends the typing notification
    _typingIdleTimer.stop();
    _typingState = "done";

    // Remove formatting from entered text
    // TODO: Offer a way to convert pasted text to mIRC formatting codes
    setFormatClear(true);
}

void InputWidget::setFormatClear(const bool global)
{
    // Apply formatting
    QTextCharFormat fmt;
    fmt.setFontWeight(QFont::Normal);
    fmt.setFontUnderline(false);
    fmt.setFontStrikeOut(false);
    fmt.setFontItalic(false);
    fmt.clearForeground();
    fmt.clearBackground();
    if (global) {
        inputLine()->setCurrentCharFormat(fmt);
    }
    else {
        setFormatOnSelection(fmt);
    }

    // Make sure UI state follows
    ui.boldButton->setChecked(false);
    ui.italicButton->setChecked(false);
    ui.underlineButton->setChecked(false);
    ui.strikethroughButton->setChecked(false);
}

void InputWidget::setFormatBold(const bool bold)
{
    // Apply formatting
    QTextCharFormat fmt;
    fmt.setFontWeight(bold ? QFont::Bold : QFont::Normal);
    mergeFormatOnSelection(fmt);
    // Make sure UI state follows
    ui.boldButton->setChecked(bold);
}

void InputWidget::setFormatItalic(const bool italic)
{
    // Apply formatting
    QTextCharFormat fmt;
    fmt.setFontItalic(italic);
    mergeFormatOnSelection(fmt);
    // Make sure UI state follows
    ui.italicButton->setChecked(italic);
}

void InputWidget::setFormatUnderline(const bool underline)
{
    // Apply formatting
    QTextCharFormat fmt;
    fmt.setFontUnderline(underline);
    mergeFormatOnSelection(fmt);
    // Make sure UI state follows
    ui.underlineButton->setChecked(underline);
}

void InputWidget::setFormatStrikethrough(const bool strike)
{
    // Apply formatting
    QTextCharFormat fmt;
    fmt.setFontStrikeOut(strike);
    mergeFormatOnSelection(fmt);
    // Make sure UI state follows
    ui.strikethroughButton->setChecked(strike);
}

void InputWidget::mergeFormatOnSelection(const QTextCharFormat& format)
{
    QTextCursor cursor = inputLine()->textCursor();
    cursor.mergeCharFormat(format);
    inputLine()->mergeCurrentCharFormat(format);
}

void InputWidget::setFormatOnSelection(const QTextCharFormat& format)
{
    QTextCursor cursor = inputLine()->textCursor();
    cursor.setCharFormat(format);
    inputLine()->setCurrentCharFormat(format);
}

QTextCharFormat InputWidget::getFormatOfWordOrSelection()
{
    QTextCursor cursor = inputLine()->textCursor();
    return cursor.charFormat();
}

void InputWidget::setStyleOptionsExpanded(bool expanded)
{
    ui.styleFrame->setVisible(expanded);
    if (expanded) {
        ui.showStyleButton->setArrowType(Qt::LeftArrow);
        ui.showStyleButton->setToolTip(tr("Hide formatting options"));
    }
    else {
        ui.showStyleButton->setArrowType(Qt::RightArrow);
        ui.showStyleButton->setToolTip(tr("Show formatting options"));
    }
}

void InputWidget::currentCharFormatChanged(const QTextCharFormat& format)
{
    fontChanged(format.font());
}

void InputWidget::on_boldButton_clicked(bool checked)
{
    setFormatBold(checked);
}

void InputWidget::on_underlineButton_clicked(bool checked)
{
    setFormatUnderline(checked);
}

void InputWidget::on_strikethroughButton_clicked(bool checked)
{
    setFormatStrikethrough(checked);
}

void InputWidget::on_italicButton_clicked(bool checked)
{
    setFormatItalic(checked);
}

void InputWidget::fontChanged(const QFont& f)
{
    ui.boldButton->setChecked(f.bold());
    ui.italicButton->setChecked(f.italic());
    ui.underlineButton->setChecked(f.underline());
    ui.strikethroughButton->setChecked(f.strikeOut());
}

void InputWidget::colorChosen(QAction* action)
{
    QTextCharFormat fmt;
    QColor color;
    if (action->data().value<QString>() == "") {
        color = Qt::transparent;
        fmt = getFormatOfWordOrSelection();
        fmt.clearForeground();
        setFormatOnSelection(fmt);
    }
    else {
        color = QColor(inputLine()->rgbColorFromMirc(action->data().value<QString>()));
        fmt.setForeground(color);
        mergeFormatOnSelection(fmt);
    }
    ui.textcolorButton->setDefaultAction(action);
    ui.textcolorButton->setIcon(createColorToolButtonIcon(icon::get("format-text-color"), color));
}

void InputWidget::colorHighlightChosen(QAction* action)
{
    QTextCharFormat fmt;
    QColor color;
    if (action->data().value<QString>() == "") {
        color = Qt::transparent;
        fmt = getFormatOfWordOrSelection();
        fmt.clearBackground();
        setFormatOnSelection(fmt);
    }
    else {
        color = QColor(inputLine()->rgbColorFromMirc(action->data().value<QString>()));
        fmt.setBackground(color);
        mergeFormatOnSelection(fmt);
    }
    ui.highlightcolorButton->setDefaultAction(action);
    ui.highlightcolorButton->setIcon(createColorToolButtonIcon(icon::get("format-fill-color"), color));
}

void InputWidget::on_showStyleButton_toggled(bool checked)
{
    setStyleOptionsExpanded(checked);
}

QIcon InputWidget::createColorToolButtonIcon(const QIcon& icon, const QColor& color)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    QPixmap image = icon.pixmap(16, 16);
    QRect target(0, 0, 16, 14);
    QRect source(0, 0, 16, 14);
    painter.fillRect(QRect(0, 14, 16, 16), color);
    painter.drawPixmap(target, image, source);

    return QIcon(pixmap);
}

// MOUSE WHEEL FILTER
MouseWheelFilter::MouseWheelFilter(QObject* parent)
    : QObject(parent)
{}

bool MouseWheelFilter::eventFilter(QObject* obj, QEvent* event)
{
    if (event->type() != QEvent::Wheel)
        return QObject::eventFilter(obj, event);
    else
        return true;
}
