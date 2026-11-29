// NvFormsWorld.cpp: typed world forms (WRLD CELL LAND LTEX TXST REFR/ACHR/ACRE/PGRE/PMIS/PBEA, world objects, WATR CLMT WTHR REGN NAVM NAVI LSCR)
// and the pieces every item-like form shares (FObject::TakeCommon).
// Field layouts: tools/reference/wbDefinitionsFNV.pas; load order/sizes cross-checked with the decompile's Load functions (addresses below).
#include "NvForms.h"

namespace NvForms
{
#define NVH [&](FCtx& X, uint32 S, const FNvField& F, int32 Idx) -> bool

// ---------------------------------------------------------------- shared object fields
// @fnv 0x004892d0 TESModel::LoadModelData (MODL/MODB/MODT/MODS/MODD)
bool ModelField(FCtx& X, FModel& M, uint32 S, const FNvField& F)
{
    FCur C = X.Cur(F);
    switch (S)
    {
    case K("MODL"): M.Path = C.Str(); M.Has = true; return true;
    case K("MODB"): M.Unknown = C.Rest(); return true;
    case K("MODT"): M.Textures = C.Rest(); return true;
    case K("MODS"):
    {
        const uint32 Count = C.U32();
        for (uint32 I = 0; I < Count && !C.Over; ++I) { FAltTex A; const int32 Len = int32(C.U32()); A.Name = C.FixedStr(Len); A.Texture = C.Id(); A.Index = C.I32(); if (!C.Over) M.Alt.Add(A); }
        return true;
    }
    case K("MODD"): M.FaceGenFlags = C.U8(); return true;
    }
    return false;
}

bool FObject::TakeCommon(FCtx& X, uint32 S, const FNvField& F)
{
    struct FMS { uint32 Sig; int32 Slot; uint32 As; };
    static const FMS Table[] = { {K("MODL"),0,K("MODL")},{K("MODB"),0,K("MODB")},{K("MODT"),0,K("MODT")},{K("MODS"),0,K("MODS")},{K("MODD"),0,K("MODD")},
        {K("MOD2"),1,K("MODL")},{K("MO2T"),1,K("MODT")},{K("MO2S"),1,K("MODS")},
        {K("MOD3"),2,K("MODL")},{K("MO3T"),2,K("MODT")},{K("MO3S"),2,K("MODS")},{K("MOSD"),2,K("MODD")},
        {K("MOD4"),3,K("MODL")},{K("MO4T"),3,K("MODT")},{K("MO4S"),3,K("MODS")} };
    for (const FMS& E : Table) if (E.Sig == S) return ModelField(X, Models[E.Slot], E.As, F);
    FCur C = X.Cur(F);
    switch (S)
    {
    case K("OBND"): for (int32 I = 0; I < 6; ++I) Bounds.V[I] = C.I16(); HasBounds = true; return true;
    case K("ICON"): Icon = C.Str(); return true;
    case K("MICO"): IconSmall = C.Str(); return true;
    case K("ICO2"): Icon2 = C.Str(); return true;
    case K("MIC2"): IconSmall2 = C.Str(); return true;
    case K("SCRI"): Script = C.Id(); return true;
    case K("DEST"): Dest.Has = true; Dest.Health = C.I32(); Dest.Count = C.U8(); Dest.Flags = C.U8(); return true;
    case K("DSTD"):
    {
        FDestStage& D = Dest.Stages.AddDefaulted_GetRef(); Dest.Has = true;
        D.HealthPercent = C.U8(); D.Index = C.U8(); D.DamageStage = C.U8(); D.Flags = C.U8(); D.SelfDamagePerSecond = C.I32();
        D.Explosion = C.Id(); D.Debris = C.Id(); D.DebrisCount = C.I32(); return true;
    }
    case K("DMDL"): if (Dest.Stages.IsEmpty()) return false; Dest.Stages.Last().Model = C.Str(); return true;
    case K("DMDT"): if (Dest.Stages.IsEmpty()) return false; Dest.Stages.Last().ModelData = C.Rest(); return true;
    case K("DSTF"): if (Dest.Stages.IsEmpty()) return false; Dest.Stages.Last().HasEnd = true; return true;
    case K("YNAM"): SoundPickup = C.Id(); return true;
    case K("ZNAM"): SoundDrop = C.Id(); return true;
    case K("ETYP"): EquipType = C.I32(); HasEquipType = true; return true;
    case K("EITM"): Enchant = C.Id(); return true;
    case K("EAMT"): EnchantAmount = C.I16(); return true;
    case K("DESC"): Description = C.Str(); return true;
    case K("REPL"): RepairList = C.Id(); return true;
    case K("BIPL"): BipedList = C.Id(); return true;
    case K("SPLO"): Spells.Add(C.Id()); return true;
    case K("EFID"): Effects.AddDefaulted_GetRef().Effect = C.Id(); return true;
    case K("EFIT"):
    {
        if (Effects.IsEmpty()) return false;
        FEffect& E = Effects.Last(); E.HasData = true; E.Magnitude = C.U32(); E.Area = C.U32(); E.Duration = C.U32(); E.Type = C.U32(); E.ActorValue = C.I32(); return true;
    }
    case K("CTDA"): case K("CTDT"): case K("CIS1"): case K("CIS2"): (Effects.IsEmpty() ? Conditions : Effects.Last().Conditions).Add(F); return true;
    case K("CNTO"): { FItem& I = Items.AddDefaulted_GetRef(); I.Item = C.Id(); I.Count = C.I32(); return true; }
    case K("COED"):
    {
        if (Items.IsEmpty()) return false;
        FItem& I = Items.Last(); I.HasExtra = true; I.ExtraOwner = C.Id(); I.ExtraGlobalOrRank = C.U32(); I.ExtraCondition = C.F32(); return true;
    }
    }
    return false;
}

// ---------------------------------------------------------------- WRLD
bool NvReadWorldspace(const UNvGameReader& R, const FNvRecord& Rec, FWorldspace& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("WRLD"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("WNAM"): Out.Parent = C.Id(); Out.HasParent = true; return true;
        case K("PNAM"): Out.ParentFlags = C.U16(); return true;
        case K("CNAM"): Out.Climate = C.Id(); return true;
        case K("NAM2"): Out.Water = C.Id(); return true;
        case K("NAM3"): Out.LodWater = C.Id(); return true;
        case K("NAM4"): Out.LodWaterHeight = C.F32(); return true;
        case K("DNAM"): Out.DefaultLandHeight = C.F32(); Out.DefaultWaterHeight = C.F32(); return true;   // src: CODE tesworldspace.cpp 0x00583560 8 bytes (fC8 land, fCC water)
        case K("ICON"): Out.MapIcon = C.Str(); return true;
        case K("MNAM"):
            Out.MapUsableWidth = C.I32(); Out.MapUsableHeight = C.I32(); Out.MapNWCellX = C.I16(); Out.MapNWCellY = C.I16(); Out.MapSECellX = C.I16(); Out.MapSECellY = C.I16();
            while (C.Left() >= 4) Out.MapExtra.Add(C.F32());
            return true;
        case K("ONAM"): Out.MapScale = C.F32(); Out.MapOffsetX = C.F32(); Out.MapOffsetY = C.F32(); return true;
        case K("INAM"): Out.ImageSpace = C.Id(); return true;
        case K("DATA"): Out.Flags = C.U8(); return true;   // src: CELL: CODE tesobjectcell_ctx2_variant.cpp 0x005422d0 (1 byte; 4-byte old form); WRLD: CODE tesworldspace.cpp 0x00583560
        case K("NAM0"): Out.ObjectMinX = C.F32(); Out.ObjectMinY = C.F32(); return true;
        case K("NAM9"): Out.ObjectMaxX = C.F32(); Out.ObjectMaxY = C.F32(); return true;
        case K("ZNAM"): Out.Music = C.Id(); return true;
        case K("XEZN"): Out.EncounterZone = C.Id(); return true;
        case K("NNAM"): Out.CanopyShadow = C.Str(); return true;
        case K("XNAM"): Out.WaterNoise = C.Str(); return true;
        case K("OFST"): Out.OffsetData = C.Rest(); return true;
        case K("IMPS"):
            while (C.Left() >= 12) { FWorldspace::FImpactSwap W; W.Material = C.U32(); W.Old = C.Id(); W.New = C.Id(); Out.ImpactSwaps.Add(W); }
            return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- CELL
// @fnv 0x005422d0 TESObjectCELL_Load: DATA flags (1 byte), XCLC 12 bytes, XCLL 44 bytes
bool NvReadCell(const UNvGameReader& R, const FNvRecord& Rec, FCell& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CELL"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): Out.Flags = C.U8(); return true;
        case K("XCLC"): Out.HasGrid = true; Out.GridX = C.I32(); Out.GridY = C.I32(); if (C.More()) Out.GridFlags = C.U32(); return true;   // src: CODE 12 bytes (CellExterior) tesobjectcell_ctx2_variant.cpp
        case K("XCLL"):   // src: CODE game reads 44 bytes (xEdit/fopdoc list 40); fog clip @32 = InteriorCellData.clipDist; other fields DOCS2
        {
            FCellLighting L; L.Ambient = C.Rgb(); L.Directional = C.Rgb(); L.Fog = C.Rgb(); L.FogNear = C.F32(); L.FogFar = C.F32();
            L.DirectionalRotXY = C.I32(); L.DirectionalRotZ = C.I32(); L.DirectionalFade = C.F32(); L.FogClip = C.F32(); L.FogPower = C.F32();
            if (C.More()) L.Extra = C.Rest();
            Out.Lighting = L; return true;
        }
        case K("IMPF"): while (C.Left() >= 30) Out.FootstepMaterials.Add(C.FixedStr(30)); return true;
        case K("LTMP"): Out.LightTemplate = C.Id(); return true;
        case K("LNAM"): Out.LightInherit = C.U32(); return true;
        case K("XCLW"): Out.WaterHeight = C.F32(); return true;   // src: CODE 4 bytes (ReadChunkInt) tesobjectcell_ctx2_variant.cpp; sentinel meaning UNPROVEN
        case K("XNAM"): Out.WaterNoise = C.Str(); return true;
        case K("XCLR"): while (C.Left() >= 4) Out.Regions.Add(C.Id()); return true;
        case K("XCIM"): Out.ImageSpace = C.Id(); return true;
        case K("XCET"): Out.UnusedXcet = C.Rest(); return true;
        case K("XEZN"): Out.EncounterZone = C.Id(); return true;
        case K("XCCM"): Out.Climate = C.Id(); return true;
        case K("XCWT"): Out.Water = C.Id(); return true;
        case K("XOWN"): Out.Owner = C.Id(); return true;
        case K("XRNK"): Out.OwnerRank = C.I32(); return true;
        case K("XGLB"): Out.OwnerGlobal = C.Id(); return true;
        case K("XCAS"): Out.AcousticSpace = C.Id(); return true;
        case K("XCMT"): Out.UnusedXcmt = C.Rest(); return true;
        case K("XCMO"): Out.Music = C.Id(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- LAND
bool NvReadLand(const UNvGameReader& R, const FNvRecord& Rec, FLand& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("LAND"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("DATA"): Out.Flags = C.U32(); return true;
        case K("VNML"):   // src: CODE tesland_od_variant.cpp writer: 3267 bytes, signed x,y,z per vertex (x127)
            if (!X.Need(F, 33 * 33 * 3)) return true;
            Out.Normals.SetNumUninitialized(33 * 33 * 3); FMemory::Memcpy(Out.Normals.GetData(), F.Bytes.GetData(), 33 * 33 * 3); return true;
        case K("VHGT"):   // src: CODE tesland_od_variant.cpp writer: float offset + 1089 s8 deltas + 3 pad; height = sum*8
            if (!X.Need(F, 4 + 33 * 33)) return true;
            Out.HeightOffset = C.F32(); Out.Heights.SetNumUninitialized(33 * 33); FMemory::Memcpy(Out.Heights.GetData(), F.Bytes.GetData() + 4, 33 * 33);
            for (int32 I = 0; I < 3; ++I) Out.HeightUnused[I] = (4 + 33 * 33 + I < F.Bytes.Num()) ? F.Bytes[4 + 33 * 33 + I] : 0;
            return true;
        case K("VCLR"):   // src: CODE tesland_od_variant.cpp writer: 3267 bytes r,g,b
            if (!X.Need(F, 33 * 33 * 3)) return true;
            Out.Colors = C.Rest(); return true;
        case K("BTXT"): case K("ATXT"):   // src: CODE writer: 8 bytes {texture, quadrant u8, pad, layer u16}; base layer = 0xFFFF
        {
            FLandLayer& L = Out.Layers.AddDefaulted_GetRef(); L.IsBase = (S == K("BTXT"));
            L.Texture = C.Id(); L.Quadrant = C.U8(); C.Skip(1); L.Layer = C.U16(); return true;
        }
        case K("VTXT"):   // src: CODE writer: 8-byte entries {u16 position, pad, float opacity}
        {
            if (Out.Layers.IsEmpty() || Out.Layers.Last().IsBase) return false;
            FLandLayer& L = Out.Layers.Last();
            while (C.Left() >= 8) { FLandLayer::FAlpha A; A.Position = C.U16(); C.Skip(2); A.Opacity = C.F32(); L.Alpha.Add(A); }
            return true;
        }
        }
        return false;
    });
}

// Height decode: running per-row sums of the signed-byte deltas, offset carried down the first column, x8 to game units.
void LandHeightGrid(const FLand& L, TArray<float>& Out)
{
    Out.SetNumZeroed(33 * 33); if (L.Heights.Num() < 33 * 33) return;
    float ColumnBase = L.HeightOffset;
    for (int32 Row = 0; Row < 33; ++Row)
    {
        float Sum = 0;
        for (int32 Col = 0; Col < 33; ++Col)
        {
            const float D = L.Heights[Row * 33 + Col];
            if (Col == 0) { ColumnBase += D; Sum = ColumnBase; } else Sum += D;
            Out[Row * 33 + Col] = Sum * 8.f;
        }
    }
}

// ---------------------------------------------------------------- LTEX / TXST
// @fnv 0x005412a0 TESLandTexture::Load
bool NvReadLandTexture(const UNvGameReader& R, const FNvRecord& Rec, FLandTexture& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("LTEX"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("ICON"): Out.Icon = C.Str(); return true;
        case K("TNAM"): Out.TextureSet = C.Id(); return true;
        case K("HNAM"): Out.Material = C.U8(); Out.Friction = C.U8(); Out.Restitution = C.U8(); return true;
        case K("SNAM"): Out.SpecularExponent = C.U8(); return true;
        case K("GNAM"): Out.Grasses.Add(C.Id()); return true;
        }
        return false;
    });
}
// @fnv 0x005928a0 BGSTextureSet::LoadForm
bool NvReadTextureSet(const UNvGameReader& R, const FNvRecord& Rec, FTextureSet& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("TXST"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("OBND"): for (int32 I = 0; I < 6; ++I) Out.Bounds.V[I] = C.I16(); Out.HasBounds = true; return true;
        case K("TX00"): Out.Tex[0] = C.Str(); return true;
        case K("TX01"): Out.Tex[1] = C.Str(); return true;
        case K("TX02"): Out.Tex[2] = C.Str(); return true;
        case K("TX03"): Out.Tex[3] = C.Str(); return true;
        case K("TX04"): Out.Tex[4] = C.Str(); return true;
        case K("TX05"): Out.Tex[5] = C.Str(); return true;
        case K("DODT"):
            Out.HasDecal = true; Out.DecalMinW = C.F32(); Out.DecalMaxW = C.F32(); Out.DecalMinH = C.F32(); Out.DecalMaxH = C.F32(); Out.DecalDepth = C.F32(); Out.DecalShininess = C.F32();
            Out.DecalParallaxScale = C.F32(); Out.DecalParallaxPasses = C.U8(); Out.DecalFlags = C.U8(); C.Skip(2); Out.DecalColor = C.Rgb(); return true;
        case K("DNAM"): Out.Flags = C.U16(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- placed references
// @fnv 0x005422d0 TESObjectCELL_Load handles the placed-reference subrecords (XTEL, XLOC, XESP, XOWN, XRDO, XPRM, XNDP, XLKR, XCNT ...)
bool NvReadRef(const UNvGameReader& R, const FNvRecord& Rec, FRef& Out, FString& Error)
{
    Out.Persistent = (Rec.Flags & 0x400) != 0; Out.InitiallyDisabled = (Rec.Flags & 0x800) != 0; Out.VisibleWhenDistant = (Rec.Flags & 0x8000) != 0;
    return Drive(R, Rec, TEXT("REFR|ACHR|ACRE|PGRE|PMIS|PBEA"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (IsScriptSig(S)) { Out.PatrolScript.Add(F); return true; }
        switch (S)
        {
        case K("NAME"): Out.Base = C.Id(); return true;
        case K("XEZN"): Out.EncounterZone = C.Id(); return true;
        case K("DATA"): X.Need(F, 24); Out.HasTransform = true; Out.Position = C.V3(); Out.RotationRadians = C.V3(); return true;   // src: CODE tesobjectrefr_ctx2_variant.cpp 0x0055af90 TransformLoad{position, rotation} 24 bytes
        case K("XSCL"): Out.Scale = C.F32(); return true;   // src: DOCS2 xEdit + fopdoc float32; game keeps the 4 bytes raw (ReadID into scale)
        case K("XTEL"):   // src: CODE teleportdata.cpp 0x0043a4e0 door, position, rotation, flags (32 bytes)
            Out.HasTeleport = true; Out.TeleportDoor = C.Id(); Out.TeleportPosition = C.V3(); Out.TeleportRotation = C.V3(); if (C.Left() >= 4) Out.TeleportNoAlarm = C.U32(); return true;
        case K("XLOC"): Out.HasLock = true; Out.LockLevel = C.U8(); C.Skip(3); Out.LockKey = C.Id(); Out.LockFlags = C.U8(); C.Skip(3); Out.LockUnknown = C.Rest(); return true;   // src: CODE extradatalist.cpp LockRecord level@0 key@4 flags@8, 20 bytes
        case K("XESP"): Out.HasEnableParent = true; Out.EnableParent = C.Id(); Out.EnableParentFlags = C.U8(); return true;   // src: CODE extradatalist.cpp ParentData{ref, flags u8}
        case K("XLKR"): Out.LinkedRef = C.Id(); return true;
        case K("XCLP"): Out.LinkedRefColor = C.Rest(); return true;   // src: UNPROVEN: no game loader case; kept raw
        case K("XOWN"): Out.Owner = C.Id(); return true;
        case K("XRNK"): Out.OwnerRank = C.I32(); return true;
        case K("XGLB"): Out.OwnerGlobal = C.Id(); return true;
        case K("XCNT"): Out.Count = C.I32(); return true;   // src: CODE LoadExtraData: int, stored as u16 (SetCount)
        case K("XRDS"): Out.Radius = C.F32(); return true;
        case K("XHLP"): Out.Health = C.F32(); return true;
        case K("XRAD"): Out.Radiation = C.F32(); return true;
        case K("XCHG"): Out.Charge = C.F32(); return true;
        case K("XAMT"): Out.AmmoType = C.Id(); return true;
        case K("XAMC"): Out.AmmoCount = C.I32(); return true;
        case K("XRDO"): Out.HasRadio = true; Out.RadioRange = C.F32(); Out.RadioBroadcastType = C.U32(); Out.RadioStatic = C.F32(); Out.RadioPositionRef = C.Id(); return true;   // src: CODE extradatalist.cpp Radio{radius, type, static %, position ref}
        case K("XPRM"):   // src: CODE extradatalist.cpp PrimitiveRecord 32 bytes {bounds, Color4, type}
            Out.HasPrimitive = true; Out.PrimitiveBounds = C.V3(); for (int32 I = 0; I < 4; ++I) Out.PrimitiveColor[I] = C.F32(); Out.PrimitiveType = C.U32(); return true;
        case K("XTRI"): Out.CollisionLayer = C.U32(); return true;   // src: CODE extradatalist.cpp TriData 4 bytes
        case K("XMBP"): Out.IsMultiBoundPrimitive = true; return true;
        case K("XMBO"): Out.BoundHalfExtents = C.V3(); return true;
        case K("XNDP"): Out.HasNavDoor = true; Out.NavDoorNavmesh = C.Id(); Out.NavDoorTriangle = C.I16(); return true;   // src: CODE extradatalist.cpp NavPortal 8 bytes {mesh, triangle u16}
        case K("XMRK"): Out.IsMapMarker = true; return true;
        case K("MMRK"): Out.IsAudioMarker = true; return true;
        case K("FNAM"): if (!Out.IsMapMarker) return false; Out.MapMarkerFlags = C.U8(); return true;
        case K("FULL"):
            if (Out.IsAudioMarker) Out.AudioMarkerName = C.Str(); else if (Out.IsMapMarker) Out.MapMarkerName = C.Str(); else return false;
            return true;
        case K("TNAM"):
            if (F.Bytes.Num() == 2 && Out.IsMapMarker) { Out.MapMarkerType = C.U8(); return true; }
            Out.PatrolTopic = C.Id(); Out.HasPatrol = true; return true;
        case K("WMI1"): Out.MapMarkerReputation = C.Id(); return true;
        case K("CNAM"): if (!Out.IsAudioMarker) return false; Out.AudioLocation = C.Id(); return true;
        case K("BNAM"): if (!Out.IsAudioMarker) return false; Out.AudioFlags = C.U32(); return true;
        case K("MNAM"): if (!Out.IsAudioMarker) return false; Out.AudioLayer2 = C.F32(); return true;
        case K("NNAM"): if (!Out.IsAudioMarker) return false; Out.AudioLayer3 = C.F32(); return true;
        case K("XSRF"): Out.SpecialRenderFlags = C.U32(); return true;
        case K("XSRD"): Out.SpecialRenderData = C.Rest(); return true;
        case K("XTRG"): Out.TargetRef = C.Id(); return true;
        case K("XMRC"): Out.MerchantContainer = C.Id(); return true;
        case K("XEMI"): Out.Emittance = C.Id(); return true;
        case K("XMBR"): Out.MultiBoundRef = C.Id(); return true;
        case K("XLCM"): Out.LevelModifier = C.I32(); return true;
        case K("XPRD"): Out.HasPatrol = true; Out.PatrolIdleTime = C.F32(); return true;
        case K("XPPA"): Out.PatrolMarker = true; return true;
        case K("INAM"): Out.PatrolIdle = C.Id(); return true;
        case K("XATO"): Out.ActivationPrompt = C.Str(); return true;
        case K("XAPD"): Out.ParentActivateOnly = C.U8(); return true;
        case K("XAPR"): { FActivateRef A; A.Ref = C.Id(); A.Delay = C.F32(); Out.ActivateParents.Add(A); return true; }
        case K("XACT"): Out.ActionFlags = C.U32(); return true;
        case K("ONAM"): Out.OpenByDefault = true; return true;
        case K("XIBS"): Out.IgnoredBySandbox = true; return true;
        case K("XPWR"): { FRef::FWaterRef W; W.Ref = C.Id(); W.Type = C.U32(); Out.ReflectedBy.Add(W); return true; }   // src: CODE extradatalist.cpp Power{ref, flags} 8 bytes: bit0 reflected by, bit1 in reflector list
        case K("XLTW"): Out.LitWater.Add(C.Id()); return true;
        case K("XDCR"): { FRef::FDecalLink D; D.Ref = C.Id(); D.Unknown = C.Rest(); Out.LinkedDecals.Add(D); return true; }
        case K("XRGD"): Out.Ragdoll = C.Rest(); return true;
        case K("XRGB"): Out.RagdollBipedData = C.Rest(); return true;
        case K("XLOD"): Out.LodData = C.Rest(); return true;
        case K("XPOD"): while (C.Left() >= 4) Out.PortalRooms.Add(C.Id()); return true;
        case K("XPTL"): Out.PortalData = C.Rest(); return true;
        case K("XOCP"): Out.OcclusionPlane = C.Rest(); return true;
        case K("XSED"): Out.SpeedTreeSeed = C.U8(); return true;
        case K("XRMR"): Out.LinkedRoomCount = C.U16(); Out.RoomHeaderUnknown = C.Rest(); return true;
        case K("XLRM"): Out.LinkedRooms.Add(C.Id()); return true;
        case K("XORD"): while (C.Left() >= 4) Out.LinkedOcclusionPlanes.Add(C.Id()); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- base world objects
// @fnv 0x0051b280 TESObjectSTAT::Load  @fnv 0x00510a90 TESObjectACTI::Load  @fnv 0x005177f0 TESObjectDOOR::Load  @fnv 0x00516580 TESObjectCONT::LoadForm
// @fnv 0x00508fd0 TESFurniture::Load  @fnv 0x0051bbc0 TESObjectTREE::LoadForm  @fnv 0x00509f80 TESGrass::LoadForm  @fnv 0x004fe890 BGSTalkingActivator::Load
// @fnv 0x004f8d50 BGSAddonNode::Load  @fnv 0x004fc540 BGSPlaceableWater::LoadForm  @fnv 0x004fe390 BGSStaticCollection::LoadForm
bool NvReadWorldObject(const UNvGameReader& R, const FNvRecord& Rec, FWorldObject& Out, FString& Error)
{
    const FString T = Rec.Signature;
    return Drive(R, Rec, TEXT("STAT|SCOL|ACTI|TACT|DOOR|CONT|FURN|LIGH|TREE|GRAS|MSTT|ADDN|PWAT|IDLM"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("SNAM"):
            if (T == TEXT("TREE")) { while (C.Left() >= 4) Out.TreeSeeds.Add(C.U32()); return true; }
            if (T == TEXT("DOOR") || T == TEXT("CONT")) Out.SoundOpen = C.Id(); else Out.SoundLooping = C.Id();
            return true;
        case K("VNAM"): if (T == TEXT("TACT")) Out.VoiceType = C.Id(); else Out.SoundActivation = C.Id(); return true;
        case K("ANAM"): if (T != TEXT("DOOR")) return false; Out.SoundClose = C.Id(); return true;
        case K("BNAM"):
            if (T == TEXT("TREE")) { const float W = C.F32(), H = C.F32(); Out.Billboard = FVector2D(W, H); return true; }
            if (T != TEXT("DOOR")) return false;
            Out.SoundLooping = C.Id(); return true;
        case K("QNAM"): if (T != TEXT("CONT")) return false; Out.SoundClose = C.Id(); return true;
        case K("RNAM"): if (T == TEXT("ACTI")) Out.RadioStation = C.Id(); else Out.SoundRandom = C.Id(); return true;
        case K("INAM"): Out.RadioTemplate = C.Id(); return true;
        case K("WNAM"): Out.WaterType = C.Id(); return true;
        case K("XATO"): Out.ActivationPrompt = C.Str(); return true;
        case K("FNAM"):
            if (T == TEXT("DOOR")) Out.DoorFlags = C.U8(); else if (T == TEXT("LIGH")) Out.FadeValue = C.F32(); else return false;   // src: CODE teslight.cpp 0x0050caf0 LightSourceData {time, radius, color, flags, falloff, FOV} 24 bytes; value+weight DOCS2
            return true;
        case K("MNAM"): Out.MarkerFlags = C.Rest(); return true;
        case K("BRUS"): Out.PassthroughSound = C.I8(); Out.HasPassthrough = true; return true;
        case K("CNAM"):
        {
            if (T != TEXT("TREE")) return false;
            FWorldObject::FTree Tr; Tr.LeafCurvature = C.F32(); Tr.MinLeafAngle = C.F32(); Tr.MaxLeafAngle = C.F32(); Tr.BranchDimming = C.F32(); Tr.LeafDimming = C.F32();
            Tr.ShadowRadius = C.I32(); Tr.RockSpeed = C.F32(); Tr.RustleSpeed = C.F32(); Out.Tree = Tr; return true;
        }
        case K("ONAM"):
            if (T != TEXT("SCOL")) return false;
            Out.Parts.AddDefaulted_GetRef().Static = C.Id(); return true;
        case K("DNAM"):
            if (T == TEXT("ADDN")) { Out.ParticleCap = C.U16(); Out.AddonUnknown = C.Rest(); return true; }
            if (T == TEXT("PWAT")) { Out.WaterFlags = C.U32(); Out.WaterRef = C.Id(); return true; }
            return false;
        case K("IDLF"): Out.IdleFlags = C.U8(); return true;
        case K("IDLC"): Out.IdleCount = C.U8(); return true;
        case K("IDLT"): Out.IdleTimer = C.F32(); return true;
        case K("IDLA"): while (C.Left() >= 4) Out.IdleAnims.Add(C.Id()); return true;
        case K("DATA"):
        {
            if (T == TEXT("CONT")) { Out.ContainerFlags = C.U8(); Out.Weight = C.F32(); return true; }
            if (T == TEXT("MSTT")) { Out.OnLocalMap = C.U8(); return true; }
            if (T == TEXT("ADDN")) { Out.NodeIndex = C.I32(); return true; }
            if (T == TEXT("LIGH"))
            {
                FWorldObject::FLight L; L.Time = C.I32(); L.Radius = C.U32(); L.Color = C.Rgb(); L.Flags = C.U32(); L.FalloffExponent = C.F32(); L.Fov = C.F32(); L.Value = C.U32(); L.Weight = C.F32();
                Out.Light = L; return true;
            }
            if (T == TEXT("GRAS"))
            {
                FWorldObject::FGrass G; G.Density = C.U8(); G.MinSlope = C.U8(); G.MaxSlope = C.U8(); C.Skip(1); G.UnitFromWaterAmount = C.U16(); C.Skip(2); G.UnitFromWaterType = C.U32();
                G.PositionRange = C.F32(); G.HeightRange = C.F32(); G.ColorRange = C.F32(); G.WavePeriod = C.F32(); G.Flags = C.U8(); Out.Grass = G; return true;
            }
            if (T == TEXT("SCOL"))
            {
                if (Out.Parts.IsEmpty()) return false;
                while (C.Left() >= 28) { FWorldObject::FPart::FPlace P; P.Pos = C.V3(); P.Rot = C.V3(); P.Scale = C.F32(); Out.Parts.Last().Places.Add(P); }
                return true;
            }
            return false;
        }
        }
        return false;
    });
}

// ---------------------------------------------------------------- WATR
// @fnv 0x0057ef80 TESWaterForm::Load
bool NvReadWater(const UNvGameReader& R, const FNvRecord& Rec, FWater& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("WATR"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        auto Visual = [&]()
        {
            Out.HasVisual = true; const int32 Words = C.N / 4;
            for (int32 I = 0; I < Words; ++I) { const uint32 W = NvRead::U32(C.D + I * 4); float Fl; FMemory::Memcpy(&Fl, &W, 4); Out.Rest.Add(Fl); }
            auto Word = [&](int32 I) { return I < Out.Rest.Num() ? Out.Rest[I] : 0.f; };
            auto Colour = [&](int32 I) { const uint8* P = C.D + I * 4; return (I + 1) * 4 <= C.N ? FColor(P[0], P[1], P[2], 255) : FColor(); };
            Out.SunPower = Word(4); Out.Reflectivity = Word(5); Out.Fresnel = Word(6); Out.AboveFogNear = Word(8); Out.AboveFogFar = Word(9);
            Out.Shallow = Colour(10); Out.Deep = Colour(11); Out.Reflection = Colour(12);
            if (C.N % 4 >= 2) Out.Damage = NvRead::U16(C.D + Words * 4);
        };
        switch (S)
        {
        case K("NNAM"): Out.NoiseMap = C.Str(); return true;
        case K("ANAM"): Out.Opacity = C.U8(); return true;
        case K("FNAM"): Out.Flags = C.U8(); return true;
        case K("MNAM"): Out.MaterialId = C.Str(); return true;
        case K("SNAM"): Out.Sound = C.Id(); return true;
        case K("XNAM"): Out.ActorEffect = C.Id(); return true;
        case K("DATA"): if (F.Bytes.Num() <= 3) { Out.Damage = C.U16(); return true; } Visual(); return true;
        case K("DNAM"): Visual(); return true;
        case K("GNAM"): Out.RelatedDay = C.Id(); Out.RelatedNight = C.Id(); Out.RelatedUnder = C.Id(); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- CLMT
// @fnv 0x0052ac90 TESClimate::Load
bool NvReadClimate(const UNvGameReader& R, const FNvRecord& Rec, FClimate& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("CLMT"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (ModelField(X, Out.Model, S, F)) return true;
        switch (S)
        {
        case K("WLST"): while (C.Left() >= 12) { FClimate::FWeatherEntry W; W.Weather = C.Id(); W.Chance = C.I32(); W.Global = C.Id(); Out.Weathers.Add(W); } return true;
        case K("FNAM"): Out.SunTexture = C.Str(); return true;
        case K("GNAM"): Out.SunGlareTexture = C.Str(); return true;
        case K("TNAM"): Out.SunriseBegin = C.U8(); Out.SunriseEnd = C.U8(); Out.SunsetBegin = C.U8(); Out.SunsetEnd = C.U8(); Out.Volatility = C.U8(); Out.MoonPhaseLengthAndFlags = C.U8(); return true;   // src: CODE tesclimate.cpp 6 bytes; times /6 = hours (medialocationcontroller.cpp GetTransTime); [5] bit7 masser, bit6 secunda, low 6 bits phase days
        }
        return false;
    });
}

// ---------------------------------------------------------------- WTHR
// @fnv 0x00580990 TESWeather::LoadForm
bool NvReadWeather(const UNvGameReader& R, const FNvRecord& Rec, FWeather& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("WTHR"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        if (ModelField(X, Out.Precipitation, S, F)) return true;
        if ((S & 0xFFFFFF00u) == K("\0IAD") && (S & 0xFF) <= 6) { Out.ImageSpace[S & 0xFF] = C.Id(); return true; }
        switch (S)
        {
        case K("MNAM"): Out.ImageSpace[1] = C.Id(); return true;
        case K("DNAM"): Out.CloudTexture[0] = C.Str(); return true;
        case K("CNAM"): Out.CloudTexture[1] = C.Str(); return true;
        case K("ANAM"): Out.CloudTexture[2] = C.Str(); return true;
        case K("BNAM"): Out.CloudTexture[3] = C.Str(); return true;
        case K("ENAM"): Out.CloudTexture[4] = C.Str(); return true;
        case K("LNAM"): Out.MaxCloudLayers = C.U32(); return true;
        case K("ONAM"): Out.CloudSpeed = C.Rest(); return true;
        case K("PNAM"): while (C.Left() >= 4) Out.CloudColors.Add(C.U32()); return true;
        case K("NAM0"): while (C.Left() >= 4) Out.Colors.Add(C.U32()); return true;   // src: CODE tesweather.cpp 0x00580990: m_auiWeatherColors[10][6]; rows 1 fog, 3 ambient, 4 sunlight (sky.cpp UpdateColors interior path); columns sunrise, day, sunset, night, high noon, midnight
        case K("FNAM"): while (C.Left() >= 4) Out.FogDistances.Add(C.F32()); return true;   // src: CODE tesweather.cpp: m_afFogDistances[6] day near, day far, night near, night far, day power, night power (sky.cpp blends 0/2 and 1/3)
        case K("HNAM"): while (C.Left() >= 4) Out.Hdr.Add(C.F32()); return true;   // src: CODE tesweather.cpp: m_afHdrParameters[14] floats
        case K("INAM"): Out.ImageSpaceParams = C.Rest(); return true;
        case K("DATA"):
            Out.WindSpeed = C.U8(); C.Skip(2); Out.TransDelta = C.U8(); Out.SunGlare = C.U8(); Out.SunDamage = C.U8(); Out.PrecipBeginFadeIn = C.U8(); Out.PrecipEndFadeOut = C.U8();
            Out.ThunderBeginFadeIn = C.U8(); Out.ThunderEndFadeOut = C.U8(); Out.ThunderFrequency = C.U8(); Out.Flags = C.U8();
            if (C.Left() >= 3) Out.LightningColor = C.Rgb();
            return true;
        case K("SNAM"): { FWeather::FSound W; W.Sound = C.Id(); W.Type = C.U32(); Out.Sounds.Add(W); return true; }
        }
        return false;
    });
}

// ---------------------------------------------------------------- REGN
// @fnv 0x004f0b10 TESRegion::Load (data entries: RDAT then one of RDOT/RDMP/RDGS/RDMD/RDMO/RDSD/RDWT/RDID/RDSI/RDSB)
bool NvReadRegion(const UNvGameReader& R, const FNvRecord& Rec, FRegion& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("REGN"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        auto Cur = [&]() -> FRegionEntry* { return Out.Entries.IsEmpty() ? nullptr : &Out.Entries.Last(); };
        switch (S)
        {
        case K("ICON"): Out.Icon = C.Str(); return true;
        case K("RCLR"): Out.MapColor = C.Rgb(); return true;
        case K("WNAM"): Out.Worldspace = C.Id(); return true;
        case K("RPLI"): Out.Areas.AddDefaulted_GetRef().EdgeFalloff = C.U32(); return true;
        case K("RPLD"):
        {
            if (Out.Areas.IsEmpty()) Out.Areas.AddDefaulted();
            while (C.Left() >= 8) { const float A = C.F32(), B = C.F32(); Out.Areas.Last().Points.Add(FVector2D(A, B)); }
            return true;
        }
        case K("RDAT"): { FRegionEntry& E = Out.Entries.AddDefaulted_GetRef(); E.Type = C.U32(); E.Override = C.U8(); E.Priority = C.U8(); return true; }
        }
        FRegionEntry* E = Cur(); if (!E) return false;
        switch (S)
        {
        case K("RDOT"):
            while (C.Left() >= 52)
            {
                FRegionEntry::FObjectRow O; O.Object = C.Id(); O.ParentIndex = C.U16(); C.Skip(2); O.Density = C.F32(); O.Clustering = C.U8(); O.MinSlope = C.U8(); O.MaxSlope = C.U8(); O.Flags = C.U8();
                O.RadiusWrtParent = C.U16(); O.Radius = C.U16(); O.MinHeight = C.F32(); O.MaxHeight = C.F32(); O.Sink = C.F32(); O.SinkVariance = C.F32(); O.SizeVariance = C.F32();
                O.AngleX = C.U16(); O.AngleY = C.U16(); O.AngleZ = C.U16(); C.Skip(6); E->Objects.Add(O);
            }
            return true;
        case K("RDMP"): E->MapName = C.Str(); return true;
        case K("RDGS"): while (C.Left() >= 8) { FRegionEntry::FGrassRow G; G.Grass = C.Id(); G.Unknown = C.U32(); E->Grasses.Add(G); } return true;
        case K("RDMD"): E->MusicType = C.U32(); return true;
        case K("RDMO"): E->Music = C.Id(); return true;
        case K("RDSI"): E->IncidentalMediaSet = C.Id(); return true;
        case K("RDSB"): E->BattleMediaSets.Add(C.Id()); return true;
        case K("RDSD"): while (C.Left() >= 12) { FRegionEntry::FSoundRow W; W.Sound = C.Id(); W.Flags = C.U32(); W.Chance = C.U32(); E->Sounds.Add(W); } return true;
        case K("RDWT"): while (C.Left() >= 12) { FRegionEntry::FWeatherRow W; W.Weather = C.Id(); W.Chance = C.U32(); W.Global = C.Id(); E->Weathers.Add(W); } return true;
        case K("RDID"): while (C.Left() >= 4) E->Imposters.Add(C.Id()); return true;
        }
        return false;
    });
}

// ---------------------------------------------------------------- NAVM / NAVI
// @fnv 0x00692950 NavMesh_Load (DATA 0x18 bytes, NVVX 12/vertex, NVTR 16/triangle, NVCA u16, NVDP 8, NVGD grid, NVEX edge links)
bool NvReadNavMesh(const UNvGameReader& R, const FNvRecord& Rec, FNavMesh& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("NAVM"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("NVER"): Out.Version = C.U32(); return true;
        case K("DATA"):
            Out.Cell = C.Id(); Out.VertexCountDeclared = C.U32(); Out.TriangleCountDeclared = C.U32(); Out.EdgeLinkCountDeclared = C.U32(); Out.CoverCountDeclared = C.U32(); Out.DoorLinkCountDeclared = C.U32();
            if (Out.TriangleCountDeclared >= 0x10000000u) { Out.TriangleCountDeclared -= 0x10000000u; Out.FlaggedBad = true; }
            return true;
        case K("NVVX"): while (C.Left() >= 12) Out.Vertices.Add(C.V3()); return true;
        case K("NVTR"):
            while (C.Left() >= 16)
            {
                FNavTriangle T; for (int32 I = 0; I < 3; ++I) T.V[I] = C.U16(); for (int32 I = 0; I < 3; ++I) T.Edge[I] = C.I16(); T.Flags = C.U16(); T.CoverFlags = C.U16(); Out.Triangles.Add(T);
            }
            return true;
        case K("NVCA"): while (C.Left() >= 2) Out.Cover.Add(C.U16()); return true;
        case K("NVDP"): while (C.Left() >= 8) { FNavMesh::FDoorLink D; D.Door = C.Id(); D.Triangle = C.U16(); C.Skip(2); Out.DoorLinks.Add(D); } return true;
        case K("NVGD"):
        {
            Out.HasGrid = true; Out.GridDivisor = C.U32(); Out.GridMaxX = C.F32(); Out.GridMaxY = C.F32(); Out.GridMin = C.V3(); Out.GridMax = C.V3();
            const uint32 Cells = FMath::Min<uint32>(Out.GridDivisor * Out.GridDivisor, 1u << 20);
            for (uint32 I = 0; I < Cells && !C.Over; ++I)
            {
                TArray<uint16>& Cell = Out.GridCells.AddDefaulted_GetRef(); const uint32 N = C.U16();   // each cell is a u16 count then u16 triangle indices (checked against the file)
                for (uint32 J = 0; J < N && !C.Over; ++J) Cell.Add(C.U16());
            }
            if (C.Over) X.Err = TEXT("NVGD cells run past the end");
            return true;
        }
        case K("NVEX"): while (C.Left() >= 10) { FNavMesh::FEdgeLink E; E.Type = C.U32(); E.Navmesh = C.Id(); E.Triangle = C.U16(); Out.EdgeLinks.Add(E); } return true;
        }
        return false;
    });
}

bool NvReadNavInfo(const UNvGameReader& R, const FNvRecord& Rec, FNavInfo& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("NAVI"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("NVER"): Out.Version = C.U32(); return true;
        case K("NVMI"):
        {
            FNavInfo::FEntry E; E.Flags = C.U32(); E.Navmesh = C.Id(); E.Location = C.Id(); E.GridY = C.I16(); E.GridX = C.I16(); E.Approx = C.V3();
            E.IsIsland = (E.Flags & 0x20) != 0;
            if (E.IsIsland)
            {
                E.IslandMin = C.V3(); E.IslandMax = C.V3(); const uint32 V = C.U16(), T = C.U16();
                for (uint32 I = 0; I < V && !C.Over; ++I) E.IslandVertices.Add(C.V3());
                for (uint32 I = 0; I < T && !C.Over; ++I) { const int32 A = C.U16(), B = C.U16(), Cc = C.U16(); E.IslandTriangles.Add(FIntVector(A, B, Cc)); }
            }
            E.PreferredPercent = C.F32(); Out.Entries.Add(E); return true;
        }
        case K("NVCI"):
        {
            FNavInfo::FConnection N; N.Navmesh = C.Id();
            for (TArray<int64>* L : { &N.Standard, &N.Preferred, &N.DoorLinks }) { const uint32 Cnt = C.U32(); for (uint32 I = 0; I < Cnt && !C.Over; ++I) L->Add(C.Id()); }
            Out.Connections.Add(N); return true;
        }
        }
        return false;
    });
}

// ---------------------------------------------------------------- LSCR
// @fnv 0x005a68d0 TESLoadScreen::Load
bool NvReadLoadScreen(const UNvGameReader& R, const FNvRecord& Rec, FLoadScreen& Out, FString& Error)
{
    return Drive(R, Rec, TEXT("LSCR"), Out, Error, NVH
    {
        FCur C = X.Cur(F);
        switch (S)
        {
        case K("ICON"): Out.Icon = C.Str(); return true;
        case K("DESC"): Out.Description = C.Str(); return true;
        case K("WMI1"): Out.LoadScreenType = C.Id(); return true;
        case K("LNAM"): { FLoadScreen::FLoc L; L.Direct = C.Id(); L.World = C.Id(); L.GridY = C.I16(); L.GridX = C.I16(); Out.Locations.Add(L); return true; }
        }
        return false;
    });
}

NV_FORM("WRLD", FWorldspace, NvReadWorldspace);
NV_FORM("CELL", FCell, NvReadCell);
NV_FORM("LAND", FLand, NvReadLand);
NV_FORM("LTEX", FLandTexture, NvReadLandTexture);
NV_FORM("TXST", FTextureSet, NvReadTextureSet);
NV_FORM("REFR", FRef, NvReadRef);
NV_FORM("ACHR", FRef, NvReadRef);
NV_FORM("ACRE", FRef, NvReadRef);
NV_FORM("PGRE", FRef, NvReadRef);
NV_FORM("PMIS", FRef, NvReadRef);
NV_FORM("PBEA", FRef, NvReadRef);
NV_FORM("STAT", FWorldObject, NvReadWorldObject);
NV_FORM("SCOL", FWorldObject, NvReadWorldObject);
NV_FORM("ACTI", FWorldObject, NvReadWorldObject);
NV_FORM("TACT", FWorldObject, NvReadWorldObject);
NV_FORM("DOOR", FWorldObject, NvReadWorldObject);
NV_FORM("CONT", FWorldObject, NvReadWorldObject);
NV_FORM("FURN", FWorldObject, NvReadWorldObject);
NV_FORM("LIGH", FWorldObject, NvReadWorldObject);
NV_FORM("TREE", FWorldObject, NvReadWorldObject);
NV_FORM("GRAS", FWorldObject, NvReadWorldObject);
NV_FORM("MSTT", FWorldObject, NvReadWorldObject);
NV_FORM("ADDN", FWorldObject, NvReadWorldObject);
NV_FORM("PWAT", FWorldObject, NvReadWorldObject);
NV_FORM("IDLM", FWorldObject, NvReadWorldObject);
NV_FORM("WATR", FWater, NvReadWater);
NV_FORM("CLMT", FClimate, NvReadClimate);
NV_FORM("WTHR", FWeather, NvReadWeather);
NV_FORM("REGN", FRegion, NvReadRegion);
NV_FORM("NAVM", FNavMesh, NvReadNavMesh);
NV_FORM("NAVI", FNavInfo, NvReadNavInfo);
NV_FORM("LSCR", FLoadScreen, NvReadLoadScreen);
}  // namespace NvForms
