// Copyright (c) 2014-2024, The Monero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "oshelper.h"

#include <algorithm>
#include <unordered_set>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QFileDialog>
#include <QScreen>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWindow>
#include <QDir>
#include <QDebug>
#include <QDesktopServices>
#include <QFileInfo>
#include <QString>
#include <QUrl>
#include <QByteArray>
#include <QRandomGenerator>
#ifdef Q_OS_MAC
#include <QEventLoop>
#include <QThread>
#include "qt/macoshelper.h"
#endif
#ifdef Q_OS_WIN
#include <shlobj.h>
#include <windows.h>
#endif
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include "qt/utils.h"
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QEventLoop>
#include <QTimer>
#endif

#include "QR-Code-scanner/Decoder.h"
#include "qt/ScopeGuard.h"
#include "NetworkType.h"

namespace
{

std::unordered_set<QWindow *> hideVisibleWindows()
{
    std::unordered_set<QWindow *> hidden;
    const QWindowList windows = QGuiApplication::allWindows();
    for (QWindow *window : windows)
    {
        // Qt never re-maps a hidden XEmbed tray icon window
        if (window->isVisible() && window->objectName() != QLatin1String("QSystemTrayIconSysWindow"))
        {
            hidden.emplace(window);
            window->hide();
        }
    }
#if defined(Q_OS_MAC)
    // Let Qt submit the native hide operations before blocking the GUI thread.
    QGuiApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    // Give WindowServer time to finish removing the window.
    QThread::msleep(100);
#endif
    return hidden;
}

void showWindows(const std::unordered_set<QWindow *> &windows)
{
    for (QWindow *window : windows)
    {
        window->show();
    }
}

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
bool isWayland()
{
    if (QGuiApplication::platformName().contains("wayland", Qt::CaseInsensitive))
    {
        return true;
    }

    if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
    {
        return true;
    }

    return QString::fromLocal8Bit(qgetenv("XDG_SESSION_TYPE")).compare(QStringLiteral("wayland"), Qt::CaseInsensitive) == 0;
}

QVariant unwrapDbusVariant(const QVariant &value)
{
    if (value.canConvert<QDBusVariant>())
    {
        return value.value<QDBusVariant>().variant();
    }
    return value;
}
#endif

} // namespace

#if defined(Q_OS_WIN)
bool openFolderAndSelectItem(const QString &filePath)
{
    struct scope {
        ~scope() { ::CoTaskMemFree(pidl); }
        PIDLIST_ABSOLUTE pidl = nullptr;
    } scope;

    SFGAOF flags;
    HRESULT result = ::SHParseDisplayName(filePath.toStdWString().c_str(), nullptr, &scope.pidl, 0, &flags);
    if (result != S_OK)
    {
        qWarning() << "SHParseDisplayName failed" << result << "file path" << filePath;
        return false;
    }

    result = ::SHOpenFolderAndSelectItems(scope.pidl, 0, nullptr, 0);
    if (result != S_OK)
    {
        qWarning() << "SHOpenFolderAndSelectItems failed" << result << "file path" << filePath;
        return false;
    }

    return true;
}
#endif

OSHelper::OSHelper(QObject *parent) : QObject(parent)
{
    if (qGuiApp)
    {
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, &OSHelper::updateSecureInput);
    }
}

OSHelper::~OSHelper()
{
    m_secureInputOwners.clear();
    updateSecureInput();
}

void OSHelper::setSecureInput(QObject *owner, bool enable)
{
    if (!owner)
    {
        return;
    }

    if (enable)
    {
        if (!m_secureInputOwners.contains(owner))
        {
            m_secureInputOwners.insert(owner);
            connect(owner, &QObject::destroyed, this, &OSHelper::onSecureInputOwnerDestroyed, Qt::UniqueConnection);
        }
    }
    else if (m_secureInputOwners.remove(owner))
    {
        disconnect(owner, &QObject::destroyed, this, &OSHelper::onSecureInputOwnerDestroyed);
    }

    updateSecureInput();
}

void OSHelper::onSecureInputOwnerDestroyed(QObject *owner)
{
    m_secureInputOwners.remove(owner);
    updateSecureInput();
}

void OSHelper::updateSecureInput()
{
    const bool active = !qGuiApp || QGuiApplication::applicationState() == Qt::ApplicationActive;
    const bool enable = active && !m_secureInputOwners.isEmpty();
    if (enable == m_secureInputEnabled)
    {
        return;
    }
    m_secureInputEnabled = enable;
#if defined(Q_OS_MAC)
    MacOSHelper::setSecureEventInput(enable);
#endif
}

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
void OSHelper::resetScreenshotPortalResponse()
{
    m_screenshotPortalResponseReceived = false;
    m_screenshotPortalResponse = 1;
    m_screenshotPortalResults.clear();
}

void OSHelper::handleScreenshotPortalResponse(uint responseCode, const QVariantMap &responseResults)
{
    m_screenshotPortalResponseReceived = true;
    m_screenshotPortalResponse = responseCode;
    m_screenshotPortalResults = responseResults;
    emit screenshotPortalResponseReceived();
}

QImage OSHelper::screenshotPortal()
{
    if (m_screenshotPortalInProgress)
    {
        qWarning() << "XDG screenshot portal request is already in progress";
        return QImage();
    }

    m_screenshotPortalInProgress = true;
    const auto resetInProgress = sg::make_scope_guard([this]() {
        m_screenshotPortalInProgress = false;
    });

    QDBusConnection sessionBus = QDBusConnection::sessionBus();
    QDBusInterface portal(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Screenshot"),
        sessionBus);
    if (!portal.isValid())
    {
        qWarning() << "XDG screenshot portal is unavailable:" << sessionBus.lastError().message();
        return QImage();
    }

    resetScreenshotPortalResponse();

    const QString handleToken = QStringLiteral("monero_gui_%1_%2")
        .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))
        .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
    QString sender = sessionBus.baseService();
    if (sender.startsWith(QLatin1Char(':')))
    {
        sender.remove(0, 1);
    }
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    if (sender.isEmpty())
    {
        qWarning() << "XDG screenshot portal cannot determine DBus sender name";
        return QImage();
    }

    QString requestPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, handleToken);
    if (!sessionBus.connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            requestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handleScreenshotPortalResponse(uint,QVariantMap))))
    {
        qWarning() << "Failed to connect to XDG screenshot portal response";
        return QImage();
    }

    const auto disconnectRequest = sg::make_scope_guard([this, sessionBus, &requestPath]() mutable {
        sessionBus.disconnect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            requestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handleScreenshotPortalResponse(uint,QVariantMap)));
    });

    QVariantMap options;
    options.insert(QStringLiteral("interactive"), true);
    options.insert(QStringLiteral("modal"), true);
    options.insert(QStringLiteral("handle_token"), handleToken);

    QDBusPendingReply<QDBusObjectPath> reply = portal.asyncCallWithArgumentList(
        QStringLiteral("Screenshot"),
        QVariantList{QString(), options});
    reply.waitForFinished();
    if (reply.isError())
    {
        qWarning() << "XDG screenshot portal request failed:" << reply.error().message();
        return QImage();
    }

    const QString returnedRequestPath = reply.value().path();
    if (returnedRequestPath != requestPath)
    {
        sessionBus.disconnect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            requestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handleScreenshotPortalResponse(uint,QVariantMap)));

        requestPath = returnedRequestPath;
        if (!sessionBus.connect(
                QStringLiteral("org.freedesktop.portal.Desktop"),
                requestPath,
                QStringLiteral("org.freedesktop.portal.Request"),
                QStringLiteral("Response"),
                this,
                SLOT(handleScreenshotPortalResponse(uint,QVariantMap))))
        {
            qWarning() << "Failed to connect to XDG screenshot portal response";
            return QImage();
        }
    }

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(this, SIGNAL(screenshotPortalResponseReceived()), &loop, SLOT(quit()));
    QObject::connect(&timer, SIGNAL(timeout()), &loop, SLOT(quit()));
    timer.start(60000);

    if (!m_screenshotPortalResponseReceived)
    {
        loop.exec();
    }

    if (!m_screenshotPortalResponseReceived)
    {
        sessionBus.asyncCall(QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            requestPath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Close")));
        qWarning() << "Timed out waiting for XDG screenshot portal response";
        return QImage();
    }
    if (m_screenshotPortalResponse != 0)
    {
        qWarning() << "XDG screenshot portal request was not approved:" << m_screenshotPortalResponse;
        return QImage();
    }

    const QVariant uriValue = unwrapDbusVariant(m_screenshotPortalResults.value(QStringLiteral("uri")));
    const QUrl uri(uriValue.toString());
    if (!uri.isLocalFile())
    {
        qWarning() << "XDG screenshot portal returned an unsupported URI:" << uri;
        return QImage();
    }

    const QString imagePath = uri.toLocalFile();
    QImage image(imagePath);
    QFile::remove(imagePath);
    if (image.isNull())
    {
        qWarning() << "Failed to load XDG screenshot portal image:" << uri;
    }
    return image;
}
#endif

QImage OSHelper::screenshot()
{
    const std::unordered_set<QWindow *> hidden = hideVisibleWindows();
    const auto unhide = sg::make_scope_guard([&hidden]() {
        showWindows(hidden);
    });

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (isWayland())
    {
        return screenshotPortal();
    }
#endif

    return QGuiApplication::primaryScreen()->grabWindow(0).toImage();
}

void OSHelper::createDesktopEntry() const
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    registerXdgMime();
#endif
}

QString OSHelper::downloadLocation() const
{
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

QList<QString> OSHelper::grabQrCodesFromScreen()
{
    QList<QString> codes;

    try
    {
        const QImage image = screenshot();
        if (image.isNull())
        {
            return codes;
        }

        const std::vector<std::string> decoded = QrDecoder().decode(image);
        std::for_each(decoded.begin(), decoded.end(), [&codes](const std::string &code) {
            codes.push_back(QString::fromStdString(code));
        });
    }
    catch (const std::exception &e)
    {
        qWarning() << "QR screen capture: decoder exception:" << e.what();
    }

    return codes;
}

bool OSHelper::openFile(const QString &filePath) const
{
    QString canonicalFilePath = QFileInfo(filePath).canonicalFilePath();
    QUrl url = QUrl::fromLocalFile(canonicalFilePath);
    if (!url.isValid())
    {
        qWarning() << "Malformed file path" << canonicalFilePath << url.errorString();
        return false;
    }
    return QDesktopServices::openUrl(url);
}

bool OSHelper::openContainingFolder(const QString &filePath) const
{
    QString canonicalFilePath = QFileInfo(filePath).canonicalFilePath();
#if defined(Q_OS_WIN)
    if (openFolderAndSelectItem(QDir::toNativeSeparators(canonicalFilePath)))
    {
        return true;
    }
#elif defined(Q_OS_MAC)
    if (MacOSHelper::openFolderAndSelectItem(QUrl::fromLocalFile(canonicalFilePath)))
    {
        return true;
    }
#endif

    QUrl url = QUrl::fromLocalFile(QFileInfo(filePath).canonicalPath());
    if (!url.isValid())
    {
        qWarning() << "Malformed file path" << canonicalFilePath << url.errorString();
        return false;
    }
    return QDesktopServices::openUrl(url);
}

QString OSHelper::openSaveFileDialog(const QString &title, const QString &folder, const QString &filename) const
{
    const QString hint = (folder.isEmpty() ? "" : folder + QDir::separator()) + filename;
    return QFileDialog::getSaveFileName(nullptr, title, hint);
}

bool OSHelper::isCapsLock() const
{
#if defined(Q_OS_WIN)
    return (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
#elif defined(Q_OS_MAC)
    return MacOSHelper::isCapsLock();
#else
    return false;
#endif
}

QString OSHelper::temporaryPath() const
{
    return QDir::tempPath();
}

bool OSHelper::isWritableDirectory(const QString &path) const
{
    const QFileInfo info(path);
    return info.exists() && info.isDir() && info.isWritable();
}

QString OSHelper::randomPassword(int numBytes) const
{
    numBytes = qBound(16, numBytes, 128);

    QByteArray buf(numBytes, Qt::Uninitialized);
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < numBytes; ++i)
        buf[i] = char(rng->generate() & 0xFF);

    return QString::fromLatin1(buf.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool OSHelper::installed() const
{
#ifdef Q_OS_WIN
    static constexpr const wchar_t installKey[] =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Monero GUI Wallet_is1";
    static constexpr const wchar_t installValue[] = L"InstallLocation";

    DWORD size;
    LSTATUS status =
        ::RegGetValueW(HKEY_LOCAL_MACHINE, installKey, installValue, RRF_RT_REG_SZ, nullptr, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return false;
    }
    if (status != ERROR_SUCCESS)
    {
        qCritical() << "RegGetValueW failed (get size)" << status;
        return false;
    }

    std::wstring installLocation;
    installLocation.resize(size / sizeof(std::wstring::value_type));
    size = installLocation.size() * sizeof(std::wstring::value_type);
    status = ::RegGetValueW(
        HKEY_LOCAL_MACHINE,
        installKey,
        installValue,
        RRF_RT_REG_SZ,
        nullptr,
        &installLocation[0],
        &size);
    if (status != ERROR_SUCCESS)
    {
        qCritical() << "RegGetValueW Failed (read)" << status;
        return false;
    }

    const QDir installDir(QString(reinterpret_cast<const QChar *>(&installLocation[0])));
    return installDir == QDir(QCoreApplication::applicationDirPath());
#else
    return false;
#endif
}

std::pair<quint8, QString> OSHelper::getNetworkTypeAndAddressFromFile(const QString &wallet)
{
    quint8 networkType = NetworkType::MAINNET;
    QString address = QString("");
    // attempt to retreive wallet address
    QFile file(wallet + ".address.txt");
    if(file.open(QFile::ReadOnly | QFile::Text)){
        QString _address = QString(file.readAll());
        if(!_address.isEmpty()){
            address = _address;
            if(address.startsWith("5") || address.startsWith("7")){
                networkType = NetworkType::STAGENET;
            } else if(address.startsWith("9") || address.startsWith("A")){
                networkType = NetworkType::TESTNET;
            }
        }

        file.close();
    }
    return std::make_pair(networkType, address);
}

quint8 OSHelper::getNetworkTypeFromFile(const QString &keysPath, quint8 fallbackNetworkType) const
{
    QString walletPath = keysPath;
    if(keysPath.endsWith(".keys")){
        walletPath = keysPath.mid(0,keysPath.length()-5);
    }
    const auto networkTypeAndAddress = getNetworkTypeAndAddressFromFile(walletPath);
    return networkTypeAndAddress.second.isEmpty() ? fallbackNetworkType : networkTypeAndAddress.first;
}

int OSHelper::openSeedTemplate() const
{
    static const QTemporaryDir directory(QDir::tempPath() + "/monero-seed-template-XXXXXX");
    if (!directory.isValid())
    {
        qWarning() << "Failed to create seed template directory" << directory.errorString();
        return -2;
    }

    const QString path = directory.filePath("seed_template.pdf");
    if (!QFile::exists(path) && !QFile::copy(":/wizard/template.pdf", path))
    {
        qWarning() << "Failed to copy seed template";
        return -2;
    }

    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    {
        qWarning() << "Failed to read seed template" << file.errorString();
        return -2;
    }
    if (hash.result().toHex() != seedTemplateHash)
    {
        qWarning() << "Seed template integrity check failed";
        return -1;
    }
    file.close();

    return openFile(path) ? 0 : -2;
}
