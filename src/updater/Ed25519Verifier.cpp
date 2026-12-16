// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <updater/Ed25519Verifier.h>

#include <openssl/evp.h>

namespace Ed25519Verifier
{

static QByteArray fromHex(const QString &hex)
{
    return QByteArray::fromHex(hex.toLatin1());
}

bool verify(const QString &publicKeyHex, const QByteArray &message,
            const QByteArray &signature)
{
    const QByteArray pub = fromHex(publicKeyHex.trimmed());
    if (pub.size() != 32 || signature.size() != 64 || publicKeyHex.trimmed().size() != 64)
        return false;

    EVP_PKEY *key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                                                reinterpret_cast<const unsigned char *>(pub.constData()),
                                                static_cast<size_t>(pub.size()));
    if (!key)
        return false;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) {
        EVP_PKEY_free(key);
        return false;
    }

    bool ok = false;
    if (EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1) {
        const int rc = EVP_DigestVerify(ctx,
                                        reinterpret_cast<const unsigned char *>(signature.constData()),
                                        static_cast<size_t>(signature.size()),
                                        reinterpret_cast<const unsigned char *>(message.constData()),
                                        static_cast<size_t>(message.size()));
        ok = (rc == 1);
    }

    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    return ok;
}

} // namespace Ed25519Verifier
