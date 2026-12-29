#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>

void progress_hash(const void *buffer, char out[65])
{
    unsigned char digest[32];
    static const char hex[] = "0123456789abcdef";
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0)
        return;
    if (BCryptHash(alg, NULL, 0, (PUCHAR)buffer, 13192, digest, sizeof digest) >= 0) {
        for (unsigned i = 0; i < sizeof digest; ++i) {
            out[i*2] = hex[digest[i] >> 4];
            out[i*2+1] = hex[digest[i] & 15];
        }
        out[64] = 0;
    }
    BCryptCloseAlgorithmProvider(alg, 0);
}

unsigned long long progress_ms(void)
{
    return GetTickCount64();
}
