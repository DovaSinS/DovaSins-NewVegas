#pragma once
#include "CoreMinimal.h"

// Reused from Nukacola's current binary/text helpers; kept independent of
// the older committed Skyrim header used by this fork's buildable baseline.
namespace NvRead
{
inline uint32 U32(const uint8* P) { uint32 V; FMemory::Memcpy(&V,P,4); return V; }
inline uint16 U16(const uint8* P) { uint16 V; FMemory::Memcpy(&V,P,2); return V; }
inline float F32(const uint8* P) { float V; FMemory::Memcpy(&V,P,4); return V; }
inline FString Sig4(const uint8* P) { return FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P),4); }
inline FString Cp1252(const uint8* P,int32 N)
{
    static const uint16 Hi[32]={0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,
        0x90,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178};
    FString S; int32 L=0; while (L<N && P[L]) ++L; S.Reserve(L);
    for (int32 I=0;I<L;++I) S.AppendChar(TCHAR(P[I]>=0x80 && P[I]<0xA0?Hi[P[I]-0x80]:P[I]));
    return S;
}
}
