// Copyright (c) 2026, The Monero Project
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

#include "TrezorSeed.h"

#include <cstring>

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QStringList>

#include "cryptonote_basic/account.h"
#include "string_tools.h"

#include "Bip39English.h"

namespace
{
    QStringList splitSeed(const QString &seed)
    {
        return seed.simplified().toLower().split(' ');
    }

    // PBKDF2 with HMAC-SHA512 and 2048 rounds. The first block has all 64 bytes of the BIP39 seed.
    QByteArray deriveBip39Seed(const QByteArray &words, const QByteArray &salt)
    {
        QMessageAuthenticationCode hmac(QCryptographicHash::Sha512, words);
        hmac.addData(salt + QByteArray::fromHex("00000001"));
        QByteArray block = hmac.result();
        QByteArray result = block;
        for (int round = 1; round < 2048; ++round) {
            hmac.reset();
            hmac.addData(block);
            block = hmac.result();
            for (int i = 0; i < result.size(); ++i)
                result[i] = result[i] ^ block[i];
        }
        return result;
    }

    // SLIP-0010 for ed25519, https://github.com/satoshilabs/slips/blob/master/slip-0010.md
    QByteArray deriveSpendKey(const QString &seed, const QString &passphrase)
    {
        const QByteArray words = splitSeed(seed).join(' ').toUtf8();
        const QByteArray salt = "mnemonic" + passphrase.normalized(QString::NormalizationForm_KD).toUtf8();

        // The first half is the private key, the second half is the chain code.
        QByteArray node = QMessageAuthenticationCode::hash(deriveBip39Seed(words, salt), "ed25519 seed", QCryptographicHash::Sha512);
        for (const char index : {44, 128, 0}) {
            const QByteArray child = QByteArray(1, '\0') + node.left(32) + QByteArray::fromHex("800000") + index;
            node = QMessageAuthenticationCode::hash(child, node.right(32), QCryptographicHash::Sha512);
        }
        return node.left(32);
    }
}

bool trezorSeedValid(const QString &seed)
{
    static const QStringList wordList = QString::fromLatin1(bip39English).split(' ');

    const QStringList words = splitSeed(seed);
    if (words.size() != 12 && words.size() != 18 && words.size() != 24)
        return false;

    // Every word stands for 11 bits. The last bits are the checksum, one for every three words.
    QByteArray data;
    int buffer = 0;
    int bits = 0;
    for (const QString &word : words) {
        const int index = wordList.indexOf(word);
        if (index < 0)
            return false;
        buffer = (buffer << 11) | index;
        bits += 11;
        while (bits >= 8) {
            bits -= 8;
            data.append(static_cast<char>(buffer >> bits));
            buffer &= (1 << bits) - 1;
        }
    }

    const int checksumBits = words.size() / 3;
    int checksum = buffer;
    if (bits == 0) {
        // 24 words end on a full byte
        checksum = static_cast<quint8>(data.back());
        data.chop(1);
    }

    const QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    return checksum == static_cast<quint8>(hash[0]) >> (8 - checksumBits);
}

TrezorAccount trezorAccountFromSeed(const QString &seed, const QString &passphrase, NetworkType::Type nettype)
{
    const QByteArray derivedKey = deriveSpendKey(seed, passphrase);
    crypto::secret_key recoveryKey;
    std::memcpy(&unwrap(unwrap(recoveryKey)), derivedKey.constData(), sizeof(recoveryKey));

    // Reduces the key modulo the order of the curve, like the Trezor does.
    cryptonote::account_base account;
    account.generate(recoveryKey, true);

    return {
        QString::fromStdString(account.get_public_address_str(static_cast<cryptonote::network_type>(nettype))),
        QString::fromStdString(epee::string_tools::pod_to_hex(unwrap(unwrap(account.get_keys().m_spend_secret_key))))
    };
}
