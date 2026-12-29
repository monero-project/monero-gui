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

#ifndef OSHELPER_H
#define OSHELPER_H

#include <QList>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QVariantMap>
#endif
/**
 * @brief The OSHelper class - exports to QML some OS-related functions
 */
class OSHelper : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool installed READ installed CONSTANT);

public:
    static constexpr char seedTemplateHash[] = "bcca2abd0ecff56423b4b04e81b2506c6b22bc5f5ef568251d2fbabc966755ef";

    explicit OSHelper(QObject *parent = 0);
    ~OSHelper() override;

    Q_INVOKABLE void createDesktopEntry() const;
    Q_INVOKABLE QString downloadLocation() const;
    Q_INVOKABLE QList<QString> grabQrCodesFromScreen();
    Q_INVOKABLE bool openFile(const QString &filePath) const;
    Q_INVOKABLE bool openContainingFolder(const QString &filePath) const;
    Q_INVOKABLE QString openSaveFileDialog(const QString &title, const QString &folder, const QString &filename) const;
    Q_INVOKABLE QString temporaryPath() const;
    Q_INVOKABLE bool isWritableDirectory(const QString &path) const;
    Q_INVOKABLE QString randomPassword(int numBytes = 32) const;
    Q_INVOKABLE bool isCapsLock() const;
    // macOS only; secure input is on while any owner holds a request.
    Q_INVOKABLE void setSecureInput(QObject *owner, bool enable);
    Q_INVOKABLE quint8 getNetworkTypeFromFile(const QString &keysPath, quint8 fallbackNetworkType) const;
    // 0: success, -1: integrity failure, -2: file/open failure.
    Q_INVOKABLE int openSeedTemplate() const;
    bool installed() const;

    static std::pair<quint8, QString> getNetworkTypeAndAddressFromFile(const QString &wallet);
private:
    QImage screenshot();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    QImage screenshotPortal();
    void resetScreenshotPortalResponse();

    bool m_screenshotPortalResponseReceived = false;
    uint m_screenshotPortalResponse = 1;
    QVariantMap m_screenshotPortalResults;
    bool m_screenshotPortalInProgress = false;
#endif
    void updateSecureInput();

    QSet<QObject *> m_secureInputOwners;
    bool m_secureInputEnabled = false;

signals:
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    void screenshotPortalResponseReceived();
#endif

private slots:
    void onSecureInputOwnerDestroyed(QObject *owner);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    void handleScreenshotPortalResponse(uint responseCode, const QVariantMap &responseResults);
#endif
};

#endif // OSHELPER_H
