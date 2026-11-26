// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Parts of this file follow functions of FalloutNV.exe 1.4.0.525 as rebuilt by the fnv_decomp project
// (github.com/momusdigital/fnv_decomp, CC0-1.0); the @fnv / port: tags name each one. The game logic
// they describe belongs to its owners (Bethesda Softworks / ZeniMax); no rights in it are claimed here.
// New Vegas script decoder: walks any SCDA block completely and prints it back as text.
// Format (checked against every script of the game): a script is a list of lines
//   [0x1C refIndex16]? opcode16 length16 payload[length]
// Begin = blockType16 skipBytes32 [params]; Set = varKind [refIndex16] [varIndex16] exprLen16 expr;
// If/ElseIf = skipLines16 exprLen16 expr; Else = skipLines16; calls = [paramCount16 params...].
// Expressions are space separated postfix tokens: ASCII numbers, ASCII operators, or binary value tokens.
#include "NvScript.h"
#include "NewVegasReader.h"

namespace NvScr
{
namespace
{
// Keyword table of the expression tokenizer: operator text, index = operator id (DAT_0118cad0).
const char* const GExprOps[16] = { "(", ")", "&&", "||", "<=", "<", ">=", ">", "==", "!=", "-", "+", "*", "/", "%", "~" };

FString AnsiText(const uint8* P, int32 N)
{
    FString S; S.Reserve(N);
    for (int32 I = 0; I < N; ++I) S.AppendChar(TCHAR(P[I]));
    return S;
}

// @fnv 0x004b1230
bool IsIntegerString(const FString& S)
{
    if (S.IsEmpty()) return false;
    const TCHAR C = S[0];
    if (!((C >= '0' && C <= '9') || C == '-')) return false;
    if (S.Len() == 1 && C == '-') return false;
    for (int32 I = 1; I < S.Len(); ++I) if (S[I] < '0' || S[I] > '9') return false;
    return true;
}

// @fnv 0x004b12d0
bool IsAFloat(const FString& S)
{
    if (S.IsEmpty()) return false;
    const TCHAR C = S[0];
    if (!((C >= '0' && C <= '9') || C == '-' || C == '.')) return false;
    if (S.Len() == 1 && (C == '-' || C == '.')) return false;
    bool bDot = (C == '.');
    for (int32 I = 1; I < S.Len(); ++I)
    {
        const TCHAR D = S[I];
        if ((D < '0' || D > '9') && (D != '.' || bDot)) return false;
        if (D == '.') bDot = true;
    }
    return true;
}

bool SetErr(FString* Err, const FString& Text) { if (Err && Err->IsEmpty()) *Err = Text; return false; }
bool IsXToken(const FProgram& P, int32 O, int32 E)
{
    if (O + 5 > E || P.Bytes[O] != 'X') return false;
    const uint16 Op = P.U16At(O + 1);
    return Op >= 0x1000 && Op < 0x1280;
}
}

bool FProgram::IsResultScript() const
{
    for (const FLine& L : Lines) if (L.Op == OpBegin) return false;
    return true;
}

// Port of the expression tokenizer (ExpressionEvaluator::ParseToken).
// @fnv 0x00593870
bool FProgram::Tokenize(int32 Off, int32 Size, TArray<FExprTok>& Out, FString* Err) const
{
    Out.Reset();
    const int32 E = FMath::Min(Off + Size, Bytes.Num());
    int32 O = Off;
    for (;;)
    {
        while (O < E && Bytes[O] != 0 && Bytes[O] < 0x21) ++O;
        if (O >= E || Bytes[O] == 0) break;
        FExprTok T; T.Start = O;
        bool bBeginning = true; int32 Kw = -1;
        while (O < E && Bytes[O] != 0)
        {
            const uint8 C = Bytes[O];
            if (C == 'X' && IsXToken(*this, O, E))
            {
                const int32 Len = U16At(O + 3) + 5;
                if (O + Len > E) return SetErr(Err, TEXT("call token overruns the expression"));
                O += Len; T.bBinary = true; break;
            }
            if (C == 's' || C == 'l' || C == 'f' || C == 'G' || C == 'Z' || C == 'r')
            {
                if (O + 3 > E) return SetErr(Err, TEXT("value token overruns the expression"));
                O += 3; T.bBinary = true;
                if (C == 'r') { bBeginning = false; continue; }
                break;
            }
            if (C == 'n') { if (O + 5 > E) return SetErr(Err, TEXT("number token overruns")); O += 5; T.bBinary = true; break; }
            if (C == 'z') { if (O + 9 > E) return SetErr(Err, TEXT("double token overruns")); O += 9; T.bBinary = true; break; }
            if (C == '"')
            {
                ++O; while (O < E && Bytes[O] != 0 && Bytes[O] != '"') ++O;
                if (O < E && Bytes[O] == '"') ++O;
                return SetErr(Err, TEXT("string literal inside an expression"));
            }
            if (C == ' ' || C == '\t') break;
            int32 Match = -1;
            for (int32 H = 0; H < 16 && Match < 0; ++H)
            {
                const int32 L = FCStringAnsi::Strlen(GExprOps[H]);
                if (O + L <= E && FMemory::Memcmp(Bytes.GetData() + O, GExprOps[H], L) == 0) Match = H;
            }
            if (Match >= 0)
            {
                if (bBeginning) { Kw = Match; O += FCStringAnsi::Strlen(GExprOps[Match]); }
                break;                       // inside a literal: the keyword ends the operand, not consumed
            }
            T.Text.AppendChar(TCHAR(C)); bBeginning = false; ++O;
        }
        T.End = O;
        if (Kw >= 0)
        {
            if (Kw < 2) return SetErr(Err, TEXT("parenthesis in a compiled expression"));
            T.bOperator = true; T.OpIndex = uint8(Kw);
        }
        else if (!T.bBinary && !IsIntegerString(T.Text) && !IsAFloat(T.Text))
            return SetErr(Err, FString::Printf(TEXT("bad literal '%s'"), *T.Text));
        Out.Add(MoveTemp(T));
    }
    return true;
}

// @fnv 0x005ac7a0
bool FProgram::ReadValueToken(int32 Off, int32 End, FValTok& T, TArray<uint16>* Rec, FString* Err) const
{
    T = FValTok();
    const int32 N = FMath::Min(End, Bytes.Num());
    if (Off < 0 || Off >= N) return SetErr(Err, TEXT("value token missing"));
    const TCHAR C = TCHAR(Bytes[Off]); T.Kind = C;
    auto RefOk = [&](int32 Idx) { return Idx >= 1 && Idx <= Refs.Num(); };
    switch (C)
    {
    case 'G': case 'Z':
        if (Off + 3 > N) return SetErr(Err, TEXT("truncated value token"));
        T.Index = U16At(Off + 1); T.Size = 3;
        return RefOk(T.Index) ? true : SetErr(Err, FString::Printf(TEXT("reference index %d out of range"), T.Index));
    case 's': case 'l': case 'f':
        if (Off + 3 > N) return SetErr(Err, TEXT("truncated variable token"));
        T.Index = U16At(Off + 1); T.Size = 3; return true;
    case 'n':
        if (Off + 5 > N) return SetErr(Err, TEXT("truncated number token"));
        T.Number = double(int32(U32At(Off + 1))); T.Size = 5; return true;
    case 'z':
    {
        if (Off + 9 > N) return SetErr(Err, TEXT("truncated double token"));
        double D = 0; FMemory::Memcpy(&D, Bytes.GetData() + Off + 1, 8); T.Number = D; T.Size = 9; return true;
    }
    case 'r':
    {
        if (Off + 4 > N) return SetErr(Err, TEXT("truncated remote token"));
        T.Index = U16At(Off + 1);
        if (!RefOk(T.Index)) return SetErr(Err, FString::Printf(TEXT("reference index %d out of range"), T.Index));
        const TCHAR K = TCHAR(Bytes[Off + 3]);
        if (K == 'X')
        {
            FCall Sub;
            if (!ParseCallAt(Off + 3, Sub, Rec, Err, N)) return false;
            T.VarKind = 'X'; T.Opcode = Sub.Opcode; T.CallOffset = Off + 3; T.Size = 3 + 5 + (Sub.End - Sub.Start);
            return true;
        }
        if (K == 's' || K == 'l' || K == 'f')
        {
            if (Off + 6 > N) return SetErr(Err, TEXT("truncated remote variable"));
            T.VarKind = K; T.VarIndex = U16At(Off + 4); T.Size = 6; return true;
        }
        return SetErr(Err, FString::Printf(TEXT("bad remote token '%c'"), K));
    }
    case 'X':
    {
        FCall Sub;
        if (!ParseCallAt(Off, Sub, Rec, Err, N)) return false;
        T.Opcode = Sub.Opcode; T.CallOffset = Off; T.Size = 5 + (Sub.End - Sub.Start); return true;
    }
    default: break;
    }
    return SetErr(Err, FString::Printf(TEXT("bad value token 0x%02X"), Bytes[Off]));
}

bool FProgram::ParseCallAt(int32 X, FCall& C, TArray<uint16>* Rec, FString* Err, int32 Limit) const
{
    C = FCall();
    const int32 N = Limit < 0 ? Bytes.Num() : FMath::Min(Limit, Bytes.Num());
    if (X < 0 || X + 5 > N || Bytes[X] != 'X') return SetErr(Err, TEXT("call token missing"));
    C.Opcode = U16At(X + 1);
    C.Start = X + 5; C.End = C.Start + U16At(X + 3);
    if (C.End > N) return SetErr(Err, TEXT("call overruns its container"));
    C.Cmd = FindCommand(C.Opcode);
    if (!C.Cmd) return SetErr(Err, FString::Printf(TEXT("unknown opcode 0x%04X"), C.Opcode));
    if (Rec) Rec->Add(C.Opcode);
    return ParseParams(C.Start, C.End, C.Cmd, C.Cmd->Params, C, Rec, Err);
}

// Port of the parameter walk (Script_ParseParameters) plus the trailing format values of
// ShowMessage-style commands.
// @fnv 0x005accb0
bool FProgram::ParseParams(int32 Start, int32 End, const FCommand* Cmd, const TArray<FParam>& Types, FCall& C, TArray<uint16>* Rec, FString* Err) const
{
    C.Parsed = 0; C.bOk = false; C.Args.Reset(); C.Format.Reset(); C.FormatTail = 0;
    if (Start == End) { C.bOk = true; return true; }
    if (End - Start < 2) return SetErr(Err, TEXT("truncated parameter count"));
    const int32 Count = U16At(Start); int32 O = Start + 2;
    if (Count > Types.Num()) return SetErr(Err, FString::Printf(TEXT("%d parameters, command takes %d"), Count, Types.Num()));
    for (int32 I = 0; I < Count; ++I)
    {
        FArg& A = C.Args.AddDefaulted_GetRef(); A.Type = Types[I].Type;
        const uint8 T = A.Type;
        if (ParamTypeIsReference(T))
        {
            if (O + 3 > End || Bytes[O] != 'r') return SetErr(Err, FString::Printf(TEXT("parameter %d: reference expected"), I + 1));
            A.Kind = FArg::KRef; A.Ref = U16At(O + 1); O += 3;
            if (A.Ref < 1 || A.Ref > Refs.Num()) return SetErr(Err, FString::Printf(TEXT("parameter %d: reference index %d out of range"), I + 1, A.Ref));
            continue;
        }
        switch (T)
        {
        case PString:
        {
            if (O + 2 > End) return SetErr(Err, TEXT("truncated string"));
            const int32 Len = U16At(O); O += 2;
            if (O + Len > End) return SetErr(Err, TEXT("string overruns"));
            A.Kind = FArg::KStr; A.Text = AnsiText(Bytes.GetData() + O, Len); O += Len; break;
        }
        case PInt: case PFloat: case PStage:
        {
            FValTok V;
            if (!ReadValueToken(O, End, V, Rec, Err)) return false;
            A.Kind = FArg::KValue; A.Offset = O; A.Size = V.Size; O += V.Size; break;
        }
        case PAxis:
            if (O + 1 > End) return SetErr(Err, TEXT("truncated axis"));
            A.Kind = FArg::KByte; A.Number = Bytes[O]; O += 1; break;
        case PActorValue: case PMiscStat: case PAlignment: case PEquipType: case PCriticalStage:
        case PCrimeType: case PAnimGroup: case PSex: case PFormType:
            if (O + 2 > End) return SetErr(Err, TEXT("truncated short parameter"));
            A.Kind = FArg::KShort; A.Number = int16(U16At(O)); O += 2; break;
        default:
            return SetErr(Err, FString::Printf(TEXT("parameter %d: unsupported type %d"), I + 1, T));
        }
    }
    int32 P = O;
    if (P < End && End - P >= 2)
    {
        const int32 N2 = U16At(P); P += 2;
        for (int32 K = 0; K < N2; ++K)
        {
            FValTok V;
            if (!ReadValueToken(P, End, V, Rec, Err)) { C.Parsed = O - Start; return false; }
            C.Format.Emplace(P, V.Size); P += V.Size;
        }
    }
    C.FormatTail = End - P;
    C.Parsed = P - Start;
    C.bOk = (C.FormatTail == 0) || (Cmd && Cmd->Opcode == 0x1059 && C.FormatTail == 4);
    if (!C.bOk) return SetErr(Err, FString::Printf(TEXT("%d unparsed bytes after the parameters"), C.FormatTail));
    C.Parsed = End - Start;   // the known 4-byte ShowMessage tail counts as understood
    return true;
}

// Checks one expression: tokens, binary value tokens (nested calls are recorded) and stack depth.
// Depth problems are warnings: the game reports a syntax error at run time, the bytes are fine.
bool FProgram::CheckExpr(int32 Off, int32 Size, FString* Err)
{
    TArray<FExprTok> Toks;
    if (!Tokenize(Off, Size, Toks, Err)) return false;
    int32 Depth = 0; bool bUnder = false;
    for (const FExprTok& T : Toks)
    {
        if (T.bOperator)
        {
            const int32 Need = T.OpIndex == 15 ? 1 : 2;
            if (Depth < Need) { bUnder = true; Depth = 0; } else Depth -= Need - 1;
        }
        else
        {
            if (T.bBinary)
            {
                FValTok V;
                if (!ReadValueToken(T.Start, T.End, V, &UsedOpcodes, Err)) return false;
                if (V.Size != T.End - T.Start) return SetErr(Err, TEXT("value token size differs from the tokenizer"));
            }
            ++Depth;
        }
    }
    if (bUnder) Warnings.Add(TEXT("expression: operator without operands (engine reports a syntax error)"));
    else if (Depth != 1) Warnings.Add(FString::Printf(TEXT("expression leaves %d values (engine reports a syntax error)"), Depth));
    return true;
}

void FProgram::ParseLine(FLine& L)
{
    const int32 Len = L.PayEnd - L.PayStart;
    FString Err;
    auto Bad = [&](const FString& Text)
    {
        L.bOk = false;
        int32 At = Text.Find(TEXT("unknown opcode"));   // also nested inside expressions and arguments
        if (At != INDEX_NONE)
        {
            ++UnknownOpcodes;
            const int32 Hex = Text.Find(TEXT("0x"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
            if (Hex != INDEX_NONE) UnknownList.Add(uint16(FCString::Strtoi(*Text.Mid(Hex + 2, 4), nullptr, 16)));
        }
        Problems.Add(FString::Printf(TEXT("line @%d op 0x%X: %s"), L.Offset, L.Op, *Text));
    };
    auto RefOk = [&](int32 Idx) { return Idx >= 1 && Idx <= Refs.Num(); };
    if (L.RefIndex && !RefOk(L.RefIndex)) { Bad(FString::Printf(TEXT("calling reference %d out of range"), L.RefIndex)); }
    switch (L.Op)
    {
    case OpScriptName: case OpEnd: case OpEndIf: case OpReturn:
        L.Parsed = 0;
        if (Len) Bad(TEXT("flow line with a payload"));
        return;
    case OpBegin:
    {
        if (Len < 6) { Bad(TEXT("Begin shorter than 6 bytes")); return; }
        L.BlockType = U16At(L.PayStart); L.BlockSize = U32At(L.PayStart + 2); L.Parsed = 6;
        const FBlockType* B = FindBlockType(L.BlockType);
        if (!B) { Bad(FString::Printf(TEXT("unknown block type %d"), L.BlockType)); return; }
        UsedBlocks.Add(L.BlockType);
        if (Len > 6)
        {
            L.Call.Opcode = 0; L.Call.Start = L.PayStart + 6; L.Call.End = L.PayEnd;
            if (!ParseParams(L.PayStart + 6, L.PayEnd, nullptr, B->Params, L.Call, &UsedOpcodes, &Err)) { Bad(FString::Printf(TEXT("block parameters: %s"), *Err)); L.Parsed += L.Call.Parsed; return; }
            L.Parsed += L.Call.Parsed;
        }
        return;
    }
    case OpSet:
    {
        if (Len < 5) { Bad(TEXT("Set too short")); return; }
        int32 O = L.PayStart; TCHAR K = TCHAR(Bytes[O++]);
        if (K == 'G' || K == 'r') { L.VarRef = U16At(O); O += 2; if (!RefOk(L.VarRef)) { Bad(TEXT("Set: reference index out of range")); return; } }
        if (K == 'r') { K = TCHAR(Bytes[O++]); }
        if (K != 'G') { L.VarIndex = U16At(O); O += 2; }
        if (K != 'G' && K != 's' && K != 'l' && K != 'f') { Bad(FString::Printf(TEXT("Set: bad variable kind '%c'"), K)); return; }
        L.VarKind = K;
        if (O + 2 > L.PayEnd) { Bad(TEXT("Set: expression length missing")); return; }
        L.ExprSize = U16At(O); O += 2; L.ExprOffset = O;
        if (O + L.ExprSize != L.PayEnd) { L.Parsed = O - L.PayStart; Bad(TEXT("Set: expression size does not match the line")); return; }
        L.Parsed = Len;
        if (!CheckExpr(L.ExprOffset, L.ExprSize, &Err)) { Bad(FString::Printf(TEXT("Set expression: %s"), *Err)); L.Parsed = O - L.PayStart; }
        return;
    }
    case OpIf: case OpElseIf:
    {
        if (Len < 4) { Bad(TEXT("If too short")); return; }
        L.Skip = U16At(L.PayStart); L.ExprSize = U16At(L.PayStart + 2); L.ExprOffset = L.PayStart + 4;
        if (L.ExprOffset + L.ExprSize != L.PayEnd) { L.Parsed = 4; Bad(TEXT("If: expression size does not match the line")); return; }
        L.Parsed = Len;
        if (!CheckExpr(L.ExprOffset, L.ExprSize, &Err)) { Bad(FString::Printf(TEXT("If expression: %s"), *Err)); L.Parsed = 4; }
        return;
    }
    case OpElse:
        if (Len != 2) { Bad(TEXT("Else payload is not 2 bytes")); return; }
        L.Skip = U16At(L.PayStart); L.Parsed = 2; return;
    case OpShort: case OpLong: case OpFloat: case OpRef: case OpWhile: case OpEndWhile: case OpRefCall:
        Bad(FString::Printf(TEXT("unknown opcode (flow) 0x%04X"), L.Op)); return;
    default: break;
    }
    const FCommand* Cmd = FindCommand(L.Op);
    if (!Cmd) { Bad(FString::Printf(TEXT("unknown opcode 0x%04X"), L.Op)); return; }
    UsedOpcodes.Add(L.Op);
    L.Call.Opcode = L.Op; L.Call.RefIndex = L.RefIndex; L.Call.Cmd = Cmd; L.Call.Start = L.PayStart; L.Call.End = L.PayEnd;
    const bool bOk = ParseParams(L.PayStart, L.PayEnd, Cmd, Cmd->Params, L.Call, &UsedOpcodes, &Err);
    L.Parsed = L.Call.Parsed;
    if (!bOk) Bad(FString::Printf(TEXT("%s: %s"), *Cmd->Name, *Err));
}

void FProgram::Decode()
{
    Lines.Reset(); UsedOpcodes.Reset(); UsedBlocks.Reset(); Problems.Reset(); Warnings.Reset(); UnknownList.Reset();
    BytesConsumed = 0; UnknownOpcodes = 0; bDecoded = false; bCanRun = false;
    const int32 N = Bytes.Num();
    int32 Off = 0; bool bWalk = true;
    while (Off < N)
    {
        FLine L; L.Offset = Off;
        int32 P = Off;
        if (P + 4 > N) { Problems.Add(FString::Printf(TEXT("truncated line header @%d"), Off)); bWalk = false; break; }
        uint16 Op = U16At(P); P += 2;
        if (Op == OpRefCall)
        {
            if (P + 4 > N) { Problems.Add(FString::Printf(TEXT("truncated reference prefix @%d"), Off)); bWalk = false; break; }
            L.RefIndex = U16At(P); P += 2; Op = U16At(P); P += 2;
            if (P + 2 > N) { Problems.Add(FString::Printf(TEXT("truncated line header @%d"), Off)); bWalk = false; break; }
        }
        L.Op = Op;
        const int32 Len = U16At(P); P += 2;
        L.PayStart = P; L.PayEnd = P + Len;
        if (L.PayEnd > N) { Problems.Add(FString::Printf(TEXT("line @%d overruns the script (%d > %d)"), Off, L.PayEnd, N)); bWalk = false; break; }
        L.End = L.PayEnd;
        ParseLine(L);
        BytesConsumed += (L.PayStart - L.Offset) + L.Parsed;
        Off = L.PayEnd;
        Lines.Add(MoveTemp(L));
    }
    // Block extents and jump targets
    TMap<int32, int32> LineAt; for (int32 I = 0; I < Lines.Num(); ++I) LineAt.Add(Lines[I].Offset, I);
    for (int32 I = 0; I < Lines.Num(); ++I)
    {
        FLine& L = Lines[I];
        if (L.Op == OpBegin && L.BlockType >= 0)
        {
            const int64 Target = int64(L.PayEnd) + L.BlockSize;
            const int32* T = Target == N ? nullptr : LineAt.Find(int32(Target));
            if (Target == N) L.BlockEndLine = Lines.Num();
            else if (T) L.BlockEndLine = *T;
            else { L.BlockEndLine = Lines.Num(); Problems.Add(FString::Printf(TEXT("block @%d: size does not end on a line"), L.Offset)); continue; }
            if (L.BlockEndLine < 1 || Lines[L.BlockEndLine - 1].Op != OpEnd) Warnings.Add(FString::Printf(TEXT("block @%d does not end with End"), L.Offset));
        }
        else if ((L.Op == OpIf || L.Op == OpElseIf || L.Op == OpElse) && L.bOk)
        {
            const int32 J = I + L.Skip + 1;
            if (J >= Lines.Num() || (Lines[J].Op != OpElse && Lines[J].Op != OpElseIf && Lines[J].Op != OpEndIf))
                Warnings.Add(FString::Printf(TEXT("line @%d: jump of %d lines does not land on Else/ElseIf/EndIf (compiler quirk)"), L.Offset, L.Skip));
        }
    }
    if (bHasSchr)
    {
        if (SchrSize != uint32(N)) Warnings.Add(FString::Printf(TEXT("SCHR size %u differs from SCDA %d"), SchrSize, N));
        if (SchrRefCount != uint32(Refs.Num())) Warnings.Add(FString::Printf(TEXT("SCHR reference count %u differs from %d SCRO/SCRV"), SchrRefCount, Refs.Num()));
        int32 MaxIdx = 0; for (const FLocal& L : Locals) MaxIdx = FMath::Max(MaxIdx, L.Index);
        if (SchrVarCount != uint32(Locals.Num()) && SchrVarCount != uint32(MaxIdx)) Warnings.Add(FString::Printf(TEXT("SCHR variable count %u differs from %d SLSD"), SchrVarCount, Locals.Num()));
    }
    if (BytesConsumed != N && bWalk) Problems.Add(FString::Printf(TEXT("%d of %d bytes understood"), BytesConsumed, N));
    bDecoded = bWalk;
    bCanRun = bWalk && N > 0 && Problems.Num() == 0 && BytesConsumed == N && UnknownOpcodes == 0;
}

// ------------------------------------------------------------------------------------------------ text
FString FProgram::VarText(int32 Index) const
{
    for (const FLocal& L : Locals) if (L.Index == Index && !L.Name.IsEmpty()) return L.Name;
    return FString::Printf(TEXT("var%d"), Index);
}

FString FProgram::RefText(int32 Ref, const TFunction<FString(int64)>& FormName) const
{
    if (Ref <= 0) return FString();
    if (Ref > Refs.Num()) return FString::Printf(TEXT("ref#%d?"), Ref);
    if (RefVars[Ref - 1] != 0) return VarText(RefVars[Ref - 1]);
    const int64 Form = Refs[Ref - 1];
    FString Nm = FormName ? FormName(Form) : FString();
    return Nm.IsEmpty() ? FString::Printf(TEXT("%08X"), uint32(Form)) : Nm;
}

FString FProgram::ValueToText(int32 Off, const TFunction<FString(int64)>& FormName) const
{
    FValTok V; FString Err;
    if (!ReadValueToken(Off, Bytes.Num(), V, nullptr, &Err)) return FString::Printf(TEXT("<bad value: %s>"), *Err);
    switch (V.Kind)
    {
    case 'n': return FString::Printf(TEXT("%d"), int32(V.Number));
    case 'z': return FString::SanitizeFloat(V.Number);
    case 's': case 'l': case 'f': return VarText(V.Index);
    case 'G': return RefText(V.Index, FormName);
    case 'Z': return TEXT("&") + RefText(V.Index, FormName);
    case 'r':
    {
        FString Head = RefText(V.Index, FormName) + TEXT(".");
        if (V.VarKind == 'X') { FCall C; if (ParseCallAt(V.CallOffset, C)) return Head + CallToText(C, FormName); return Head + TEXT("<call>"); }
        return Head + FString::Printf(TEXT("var%d"), V.VarIndex);
    }
    case 'X': { FCall C; if (ParseCallAt(V.CallOffset, C)) return CallToText(C, FormName); return TEXT("<call>"); }
    default: break;
    }
    return TEXT("?");
}

FString FProgram::CallToText(const FCall& C, const TFunction<FString(int64)>& FormName) const
{
    FString S;
    if (C.RefIndex) S += RefText(C.RefIndex, FormName) + TEXT(".");
    S += C.Cmd ? C.Cmd->Name : FString(TEXT("?"));
    for (const FArg& A : C.Args)
    {
        S += TEXT(" ");
        switch (A.Kind)
        {
        case FArg::KRef: S += RefText(A.Ref, FormName); break;
        case FArg::KStr: S += TEXT("\"") + A.Text + TEXT("\""); break;
        case FArg::KValue: S += ValueToText(A.Offset, FormName); break;
        case FArg::KByte: S += (A.Number >= 'A' && A.Number <= 'Z') ? FString::Printf(TEXT("%c"), TCHAR(A.Number)) : FString::FromInt(A.Number); break;
        default: S += FString::FromInt(A.Number); break;
        }
    }
    if (C.Format.Num())
    {
        S += TEXT(" ;fmt");
        for (const TPair<int32, int32>& F : C.Format) S += TEXT(" ") + ValueToText(F.Key, FormName);
    }
    return S;
}

FString FProgram::ExprToText(int32 Off, int32 Size, const TFunction<FString(int64)>& FormName) const
{
    TArray<FExprTok> Toks; FString Err;
    if (!Tokenize(Off, Size, Toks, &Err)) return FString::Printf(TEXT("<bad expression: %s>"), *Err);
    TArray<FString> St;
    for (const FExprTok& T : Toks)
    {
        if (T.bOperator)
        {
            const FString Op = ANSI_TO_TCHAR(GExprOps[T.OpIndex]);
            if (T.OpIndex == 15) { if (St.Num() < 1) return TEXT("<bad expression>"); St.Last() = TEXT("-") + St.Last(); }
            else
            {
                if (St.Num() < 2) return TEXT("<bad expression>");
                const FString R = St.Pop(); FString& Lh = St.Last();
                Lh = TEXT("(") + Lh + TEXT(" ") + Op + TEXT(" ") + R + TEXT(")");
            }
        }
        else St.Add(T.bBinary ? ValueToText(T.Start, FormName) : T.Text);
    }
    if (St.Num() != 1) return TEXT("<unbalanced expression>");
    FString R = St[0];
    if (R.StartsWith(TEXT("(")) && R.EndsWith(TEXT(")"))) R = R.Mid(1, R.Len() - 2);
    return R;
}

FString FProgram::ToText(TFunction<FString(int64)> FormName) const
{
    FString Out; int32 Ind = 0;
    auto Line = [&](const FString& Text, int32 Indent) { Out += FString::ChrN(FMath::Max(0, Indent) * 2, ' ') + Text + TEXT("\n"); };
    for (const FLine& L : Lines)
    {
        switch (L.Op)
        {
        case OpScriptName: Line(FString::Printf(TEXT("ScriptName %s"), *Name), Ind); break;
        case OpBegin:
        {
            const FBlockType* B = FindBlockType(L.BlockType);
            FString T = FString::Printf(TEXT("Begin %s"), B ? *B->Name : TEXT("?"));
            for (const FArg& A : L.Call.Args)
                T += TEXT(" ") + (A.Kind == FArg::KRef ? RefText(A.Ref, FormName) : (A.Kind == FArg::KValue ? ValueToText(A.Offset, FormName) : FString::FromInt(A.Number)));
            Line(T, Ind); ++Ind; break;
        }
        case OpEnd: --Ind; Line(TEXT("End"), Ind); break;
        case OpIf: Line(FString::Printf(TEXT("if (%s)"), *ExprToText(L.ExprOffset, L.ExprSize, FormName)), Ind); ++Ind; break;
        case OpElseIf: --Ind; Line(FString::Printf(TEXT("elseif (%s)"), *ExprToText(L.ExprOffset, L.ExprSize, FormName)), Ind); ++Ind; break;
        case OpElse: --Ind; Line(TEXT("else"), Ind); ++Ind; break;
        case OpEndIf: --Ind; Line(TEXT("endif"), Ind); break;
        case OpReturn: Line(TEXT("return"), Ind); break;
        case OpSet:
        {
            FString Target;
            if (L.VarKind == 'G') Target = RefText(L.VarRef, FormName);
            else if (L.VarRef) Target = RefText(L.VarRef, FormName) + FString::Printf(TEXT(".var%d"), L.VarIndex);
            else Target = VarText(L.VarIndex);
            Line(FString::Printf(TEXT("set %s to %s"), *Target, *ExprToText(L.ExprOffset, L.ExprSize, FormName)), Ind);
            break;
        }
        default:
            if (L.Call.Cmd) Line(CallToText(L.Call, FormName), Ind);
            else Line(FString::Printf(TEXT("; unknown opcode 0x%04X"), L.Op), Ind);
            break;
        }
    }
    return Out;
}

// ------------------------------------------------------------------------------------------------ record
TArray<TSharedPtr<FProgram>> ProgramsFromRecord(const UNvGameReader& Reader, const FNvRecord& R)
{
    TArray<TSharedPtr<FProgram>> Out;
    TSharedPtr<FProgram> Cur; int32 Stage = -1, Objective = -1;
    auto Begin = [&]()
    {
        Cur = MakeShared<FProgram>(); Out.Add(Cur);
        Cur->RecordId = R.FormId; Cur->RecordSig = R.Signature; Cur->Stage = Stage; Cur->Objective = Objective; Cur->Slot = Out.Num() - 1;
        Cur->Name = !R.EditorId.IsEmpty() ? R.EditorId : FString::Printf(TEXT("%s:%08X"), *R.Signature, uint32(R.FormId));
    };
    auto U32 = [](const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; };
    for (const FNvField& F : R.Fields)
    {
        const FString& S = F.Signature; const TArray<uint8>& B = F.Bytes;
        if (S == TEXT("INDX") && B.Num() >= 2) { uint16 V; FMemory::Memcpy(&V, B.GetData(), 2); Stage = int16(V); Objective = -1; }
        else if (S == TEXT("QOBJ") && B.Num() >= 4) { Objective = int32(U32(B.GetData())); Stage = -1; }
        else if (S == TEXT("SCHR"))
        {
            Begin(); Cur->bHasSchr = B.Num() >= 20;
            if (B.Num() >= 20)
            {
                Cur->SchrRefCount = U32(B.GetData() + 4); Cur->SchrSize = U32(B.GetData() + 8); Cur->SchrVarCount = U32(B.GetData() + 12);
                uint16 T; FMemory::Memcpy(&T, B.GetData() + 16, 2); Cur->SchrType = T;
            }
        }
        else if (S == TEXT("SCDA") || S == TEXT("SCTX") || S == TEXT("SLSD") || S == TEXT("SCVR") || S == TEXT("SCRO") || S == TEXT("SCRV"))
        {
            if (!Cur) Begin();
            if (S == TEXT("SCDA")) Cur->Bytes = B;
            else if (S == TEXT("SCTX")) Cur->Source = AnsiText(B.GetData(), B.Num());
            else if (S == TEXT("SLSD") && B.Num() >= 17) { FLocal& L = Cur->Locals.AddDefaulted_GetRef(); L.Index = int32(U32(B.GetData())); L.Type = B[16]; }
            else if (S == TEXT("SCVR")) { if (Cur->Locals.Num()) Cur->Locals.Last().Name = AnsiText(B.GetData(), B.Num()); }
            else if (S == TEXT("SCRO") && B.Num() >= 4) { Cur->Refs.Add(Reader.ResolveReference(R, U32(B.GetData()))); Cur->RefVars.Add(0); }
            else if (S == TEXT("SCRV") && B.Num() >= 4) { Cur->Refs.Add(0); Cur->RefVars.Add(int32(U32(B.GetData()))); }
        }
    }
    for (const TSharedPtr<FProgram>& P : Out) if (!P->IsEmpty()) P->Decode();
    return Out;
}
}
