#include "NifFile.h"
#include "NewVegasReader.h"
#include "GameFiles.h"

// ---- Model files (.nif): byte reader, transforms
namespace
{
	struct FR    // bounds-checked little-endian reader; any overrun sets bBad
	{
		const uint8* D = nullptr; int64 N = 0, P = 0; bool bBad = false;
		template <typename T> T Get() { T V{}; if (P + int64(sizeof(T)) > N) { bBad = true; P = N; return V; } FMemory::Memcpy(&V, D + P, sizeof(T)); P += sizeof(T); return V; }
		void Skip(int64 S) { if (S < 0 || P + S > N) { bBad = true; P = N; } else P += S; }
		FString Str(int64 L) { if (L < 0 || P + L > N) { bBad = true; P = N; return {}; } int64 E = 0; while (E < L && D[P + E]) ++E; FString S = FString::ConstructFromPtrSize((const ANSICHAR*)D + P, E); P += L; return S; }
		FString Sized() { return Str(Get<uint32>()); }
		FVector3f V3() { const float X = Get<float>(), Y = Get<float>(), Z = Get<float>(); return {X, Y, Z}; }
		FLinearColor C4() { const float R = Get<float>(), G = Get<float>(), B = Get<float>(), A = Get<float>(); return {R, G, B, A}; }   // one statement per read: arguments of one call are read in no fixed order
	};

	struct FXf    // NiAVObject transform: P' = T + S * (M * P), M from Matrix33 (stored row by row)
	{
		float M[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; FVector3f T = FVector3f::ZeroVector; float S = 1;
		FVector3f Dir(const FVector3f& V) const { return {M[0][0] * V.X + M[0][1] * V.Y + M[0][2] * V.Z, M[1][0] * V.X + M[1][1] * V.Y + M[1][2] * V.Z, M[2][0] * V.X + M[2][1] * V.Y + M[2][2] * V.Z}; }
		FVector3f Point(const FVector3f& V) const { return T + Dir(V) * S; }
		FXf Then(const FXf& Child) const    // parent * child
		{
			FXf R;
			for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) R.M[i][j] = M[i][0] * Child.M[0][j] + M[i][1] * Child.M[1][j] + M[i][2] * Child.M[2][j];
			R.T = Point(Child.T); R.S = S * Child.S;
			return R;
		}
	};

	FNifXf ToXf(const FXf& X) { FNifXf R; R.T = X.T; R.X = X.Dir({X.S, 0, 0}); R.Y = X.Dir({0, X.S, 0}); R.Z = X.Dir({0, 0, X.S}); return R; }
	void QuatRows(const FQuat4f& Q, float M[3][3])    // Gamebryo quaternion -> rotation used as M * column vector (checked: FNif::RestSame)
	{
		const float w = Q.W, x = Q.X, y = Q.Y, z = Q.Z;
		const float R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
			{2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)}, {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
		FMemory::Memcpy(M, R, sizeof(R));
	}
	void EulerRows(float Ax, float Ay, float Az, float M[3][3])    // X / Y / Z rotation keys: Rz * Ry * Rx (checked: first keys = node turn in 1,047 nodes, 227 only this way, 0 only the other)
	{
		const FQuat4f Q = FQuat4f(FVector3f(0, 0, 1), Az) * FQuat4f(FVector3f(0, 1, 0), Ay) * FQuat4f(FVector3f(1, 0, 0), Ax);
		QuatRows(FQuat4f(Q.X, Q.Y, Q.Z, Q.W), M);
	}
	FNifXf Make(const FVector3f& T, const float M[3][3], float S)
	{
		FNifXf R; R.T = T;
		R.X = FVector3f(M[0][0], M[1][0], M[2][0]) * S; R.Y = FVector3f(M[0][1], M[1][1], M[2][1]) * S; R.Z = FVector3f(M[0][2], M[1][2], M[2][2]) * S;
		return R;
	}

// ---- FParser: one .nif file into FNif (extra data, skinning, collision, shapes, effects, particles, bones)
	struct FParser
	{
		FNif& Out;
		const TArray<uint8>& Bytes;
		TArray<int64> Start, Size;
		TArray<FString> Strings;
		uint32 Bs = 0;
		bool Fo = false;   // Fallout 3 / New Vegas stream (bsver 21..34)
		FString Why;    // detail for the last failed shape

		mutable TBitArray<> Seen;   // blocks some reader opened (the rest -> FNif::NotRead)
		FR Block(int32 I) const { FR R; if (I >= 0 && I < Start.Num()) { R.D = Bytes.GetData() + Start[I]; R.N = Size[I]; if (I < Seen.Num()) Seen[I] = true; } else R.bBad = true; return R; }
		const FString& Type(int32 I) const { static const FString None; return I >= 0 && I < Out.BlockTypes.Num() ? Out.BlockTypes[I] : None; }
		FString Name(uint32 I) const { return I < uint32(Strings.Num()) ? Strings[I] : FString(); }

		int32 ObjectNET(FR& R, const FString& T, FString* Name_ = nullptr, TArray<int32>* Extras = nullptr)    // returns the first controller (-1 = none)
		{
			if (T == TEXT("BSLightingShaderProperty")) LastShaderType = int32(R.Get<uint32>());   // Shader Type (onlyT)
			const uint32 Nm = R.Get<uint32>();
			if (Name_) *Name_ = Name(Nm);
			const uint32 NE = R.Get<uint32>();                                 // extra data refs
			if (Extras) { Extras->Reset(); for (uint32 e = 0; e < NE && !R.bBad; ++e) Extras->Add(R.Get<int32>()); }
			else R.Skip(int64(NE) * 4);
			return R.Get<int32>();                                             // controller
		}
		TArray<FNif::FTextKey> TextKeys(int32 Ref)    // NiTextKeyExtraData (nif.xml): name, count, Key<string> (time, string) each
		{
			TArray<FNif::FTextKey> K;
			if (Type(Ref) != TEXT("NiTextKeyExtraData")) return K;
			FR E = Block(Ref); E.Get<uint32>();
			const uint32 N = E.Get<uint32>();
			for (uint32 k = 0; k < N && !E.bBad; ++k) { FNif::FTextKey& Tk = K.AddDefaulted_GetRef(); Tk.Time = E.Get<float>(); Tk.Text = Name(E.Get<uint32>()); }
			Ends(E, TEXT("NiTextKeyExtraData"));
			return K;
		}
		// Extra data on a node (nif.xml NiExtraData kinds): furniture spots, the model's own behavior graph, text keys. X: the node, model space.
		void Extra(int32 Ref, const FXf& X)
		{
			const FString T = Type(Ref);
			if (T == TEXT("NiTextKeyExtraData")) { Out.NodeKeys.Append(TextKeys(Ref)); return; }
			if (T != TEXT("BSFurnitureMarkerNode") && T != TEXT("BSFurnitureMarker") && T != TEXT("BSBehaviorGraphExtraData")) return;
			FR E = Block(Ref); E.Get<uint32>();                                // name
			if (T == TEXT("BSBehaviorGraphExtraData")) { Out.BehaviorGraph = Name(E.Get<uint32>()); Out.bGraphOnSkeleton = E.Get<uint8>() != 0; }
			else
			{
				const float Turn = FMath::Atan2(X.M[1][0], X.M[0][0]);         // the node's own turn round Z (markers sit on the root: 0)
				const uint32 N = E.Get<uint32>();
				for (uint32 k = 0; k < N && !E.bBad; ++k)                      // FurniturePosition (SSE): offset, heading, animation type, entry points
				{
					FNif::FMarker& M = Out.Markers.AddDefaulted_GetRef();
					if (Fo)                                                        // Fallout 3 / NV (nif.xml FurniturePosition, bsver <= 34; the game's FurnitureMark: x y z, ushort heading, byte marker number): offset, ushort orientation, ref 1 (the marker number), ref 2 (same)
					{
						M.bFallout = true; M.At = X.Point(E.V3()); M.OrientRaw = E.Get<uint16>(); M.Number = E.Get<uint8>(); E.Get<uint8>();
                        M.Heading = float(M.OrientRaw) / 1000.f + Turn; // src: FurnitureMark::GetCurrentTargetDistance 00568650; model-node turn applied like the marker position.
						M.Type = M.Number < 10 ? 2 : ((M.Number >= 10 && M.Number <= 20) || M.Number == 26) ? 1 : 0;   // src: TESFurniture::IsFurnitureSleepMarker 0x005094f0 (under 10), IsFurnitureSitMarker 0x00509510 (10..20, 26)
					}
					else { M.At = X.Point(E.V3()); M.Heading = E.Get<float>() + Turn; M.Type = E.Get<uint16>(); M.Entry = E.Get<uint16>(); }
				}
			}
			Ends(E, T);
		}
		TArray<FString> Up;      // node names on the way down (Node)
		int32 LastShaderType = 0;   // BSLightingShaderProperty Shader Type of the last one read
		bool bMarkers = false;   // root says it has editor markers (BSXFlags 0x20 or "MRK" string extra data), as OpenMW reads it
		uint32 LastFlags = 0;    // NiAVObject flags of the last AVObject read; 0x1 = hidden (OpenMW Flag_Hidden)
		int32 LastCollision = -1;
		TArray<int32> LastProps;  // property refs of the last AVObject read (Fallout 3 / NV)
		int32 GeomCount = 0;      // geometry blocks met so far in the walk (FNifShape::GeomIndex)
		TArray<int32> PropStack;  // properties of every node above the one being read, outer first (a shape's own come last and win)
		int32 LastCtrl = -1;     // first controller of the last AVObject read
		TMap<int32, FXf> NodeX;  // model-space transform of every AVObject walked (emitter / gravity objects point at them)
		TMap<int32, int32> NodeAnim;   // block -> moving node it hangs under (-1 none)
		int32 LastSkin = -1;     // skin instance of the last tri shape read
		struct FSkinned { int32 Shape, Skin; FXf X; };
		TArray<FSkinned> Skinned;      // skinned parts found in the walk: their points are placed after it (bones may come later)

// ---- Skinning and dismember partitions
		// Skinned part, bind pose (nif.xml NiSkinInstance / NiSkinData): point = sum over bones of weight x (bone node x bone's skin
		// transform) x raw point. Without vertex weights in NiSkinData: the part's own node transform (as before).
		void Skinning(const FSkinned& K)
		{
			FNifShape& S = Out.Shapes[K.Shape];
			auto Plain = [&] { for (FVector3f& P : S.Pos) P = K.X.Point(P); for (FVector3f& N : S.Normal) N = K.X.Dir(N).GetSafeNormal(); for (FVector3f& N : S.Tangent) N = K.X.Dir(N).GetSafeNormal(); for (FVector3f& N : S.Binormal) N = K.X.Dir(N).GetSafeNormal(); };
			FR I = Block(K.Skin);
			const int32 Data = I.Get<int32>(); I.Get<int32>(); I.Get<int32>();   // data, partition, skeleton root
			TArray<int32> Bones; const uint32 NB = I.Get<uint32>();
			for (uint32 b = 0; b < NB && !I.bBad; ++b) Bones.Add(I.Get<int32>());
			FR D = Block(Data);
			if (I.bBad || D.bBad || Type(Data) != TEXT("NiSkinData")) { ++Out.SkinPlain; Plain(); return; }
			auto Trafo = [](FR& R) { FXf T; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) T.M[i][j] = R.Get<float>(); T.T = R.V3(); T.S = R.Get<float>(); return T; };
			Trafo(D);                                                          // overall skin transform (not used: checked by the head-part test)
			const uint32 DB = D.Get<uint32>(); const bool bW = D.Get<uint8>() != 0;
			if (!bW || DB != NB) { ++Out.SkinPlain; Plain(); return; }
			TArray<FVector3f> P; P.SetNumZeroed(S.Pos.Num()); TArray<FVector3f> N; N.SetNumZeroed(S.Normal.Num());
			TArray<FVector3f> Tg; Tg.SetNumZeroed(S.Tangent.Num()); TArray<FVector3f> Bn; Bn.SetNumZeroed(S.Binormal.Num());   // the tangent space, moved as the normals
			TArray<float> Sum; Sum.SetNumZeroed(S.Pos.Num());
			TArray<TArray<TPair<float, uint16>>> Infl; Infl.SetNum(S.Pos.Num());
			for (uint32 b = 0; b < NB && !D.bBad; ++b)
			{
				const FXf BT = Trafo(D); D.Skip(16);                           // bone's skin transform, bounding sphere
				const FXf* BW = NodeX.Find(Bones[b]);
				const FXf M = (BW ? *BW : K.X).Then(BT);
				if (!BW) ++Out.SkinNoBone;
				FString BName; { FR Bb = Block(Bones[b]); ObjectNET(Bb, Type(Bones[b]), &BName); }
				S.Bones.Add(BName); S.BoneAt.Add(ToXf(BW ? *BW : K.X));
				const uint32 NV = D.Get<uint16>();
				for (uint32 v = 0; v < NV && !D.bBad; ++v)
				{
					const uint16 Vi = D.Get<uint16>(); const float W = D.Get<float>();
					if (Vi >= S.Pos.Num()) continue;
					P[Vi] += M.Point(S.Pos[Vi]) * W; Sum[Vi] += W;
					if (W > 0) Infl[Vi].Add({W, uint16(b)});
					if (Vi < N.Num()) N[Vi] += M.Dir(S.Normal[Vi]) * W;
					if (Vi < Tg.Num()) Tg[Vi] += M.Dir(S.Tangent[Vi]) * W;
					if (Vi < Bn.Num()) Bn[Vi] += M.Dir(S.Binormal[Vi]) * W;
				}
			}
			if (D.bBad) { ++Out.SkinPlain; Plain(); return; }
			for (int32 v = 0; v < P.Num(); ++v)
			{
				if (Sum[v] <= 0) { ++Out.SkinUnweighted; P[v] = K.X.Point(S.Pos[v]); if (v < N.Num()) N[v] = K.X.Dir(S.Normal[v]); if (v < Tg.Num()) Tg[v] = K.X.Dir(S.Tangent[v]); if (v < Bn.Num()) Bn[v] = K.X.Dir(S.Binormal[v]); continue; }
				P[v] /= Sum[v];
			}
			for (FVector3f& Nm : N) Nm = Nm.GetSafeNormal();
			for (FVector3f& Nm : Tg) Nm = Nm.GetSafeNormal();
			for (FVector3f& Nm : Bn) Nm = Nm.GetSafeNormal();
			S.Pos = MoveTemp(P); S.Normal = MoveTemp(N); S.Tangent = MoveTemp(Tg); S.Binormal = MoveTemp(Bn);
			for (TArray<TPair<float, uint16>>& F : Infl)                       // 4 strongest bones per point, weights made to add to 1
			{
				F.Sort([](const TPair<float, uint16>& A, const TPair<float, uint16>& B2) { return A.Key > B2.Key; });
				float Tot = 0; for (int32 i = 0; i < FMath::Min(4, F.Num()); ++i) Tot += F[i].Key;
				for (int32 i = 0; i < 4; ++i) { S.SkinBone.Add(i < F.Num() ? F[i].Value : 0); S.SkinWeight.Add(i < F.Num() && Tot > 0 ? F[i].Key / Tot : 0); }
			}
			++Out.SkinBones;
		}
		static void StripTris(const TArray<uint16>& Pt, TArray<uint32>& To)    // strip -> triangles, every other one flipped, degenerate ones dropped
		{
			for (int32 i = 2; i < Pt.Num(); ++i)
			{
				const uint16 A = Pt[i - 2], B = Pt[i - 1], C = Pt[i];
				if (A == B || B == C || A == C) continue;
				if (i & 1) To.Append({A, C, B}); else To.Append({A, B, C});
			}
		}
		// Fallout 3 / NV: which partitions of a skinned shape are drawn. The skin instance carries one {enabled byte, state-change byte, body part ushort} per
		// NiSkinPartition partition, and the game's skinned draw skips every partition whose enabled byte is 0. An unharmed actor has the bytes as the file stores them,
		// so the gore caps (stored off) are not drawn. The flip when a limb is shot off (limb N off + N + 200 on; N + 100 on in the cut-off copy) is not built (NvActors U_Dismember).
		// src: BSDismemberSkinInstance LoadBinary 0x00a6c900 (count, then {1, 1, 2} bytes each; "Enabled" / "State Change" / "BodyPart" names: its viewer strings 0x00a6cac0),
		//      BSBatchRenderer_RenderPassImmediately_Skinned 0x00b99110 + the DX9 partition draw 0x00e718a0 (partition i skipped when its enabled byte is 0),
		//      NiSkinPartition LoadBinary 0x00a83c30 + Partition LoadBinary 0x00a82d90 (partition layout; triangles numbered in the partition's own points, vertex map back to the shape's)
		void Dismember(const FSkinned& K)
		{
			if (Type(K.Skin) != TEXT("BSDismemberSkinInstance")) return;
			FNifShape& S = Out.Shapes[K.Shape];
			FR I = Block(K.Skin);
			I.Get<int32>(); const int32 Part = I.Get<int32>(); I.Get<int32>();   // data, partition, skeleton root
			I.Skip(int64(I.Get<uint32>()) * 4);                                // bones
			const uint32 N = I.Get<uint32>();
			for (uint32 p = 0; p < N && !I.bBad; ++p) { FNifShape::FPart& Q = S.Parts.AddDefaulted_GetRef(); Q.On = I.Get<uint8>(); Q.Change = I.Get<uint8>(); Q.BodyPart = I.Get<uint16>(); }
			FR P = Block(Part);
			bool bOk = !I.bBad && Type(Part) == TEXT("NiSkinPartition") && P.Get<uint32>() == N, bAllOn = true;
			TArray<uint32> Kept;
			for (uint32 p = 0; p < N && bOk; ++p)
			{
				const uint16 NV = P.Get<uint16>(), NT = P.Get<uint16>(), NB = P.Get<uint16>(), NS = P.Get<uint16>(), NW = P.Get<uint16>();
				P.Skip(int64(NB) * 2);                                         // bone palette
				TArray<uint16> Map;
				if (P.Get<uint8>()) for (uint16 v = 0; v < NV; ++v) Map.Add(P.Get<uint16>());
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW * 4);                // weights
				TArray<uint16> Len; for (uint16 s = 0; s < NS; ++s) Len.Add(P.Get<uint16>());
				const bool bFaces = P.Get<uint8>() != 0;
				auto Pt = [&]() -> uint16 { const uint16 i = P.Get<uint16>(); if (i >= Map.Num() || Map[i] >= S.Pos.Num()) { bOk = false; return 0; } return Map[i]; };
				TArray<uint32> Tri;
				if (bFaces && NS) for (uint16 L : Len) { TArray<uint16> St; for (uint16 i = 0; i < L; ++i) St.Add(Pt()); StripTris(St, Tri); }
				else if (bFaces) for (uint32 t = 0; t < uint32(NT) * 3; ++t) Tri.Add(Pt());
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW);                    // bone indices
				bOk &= bFaces && !P.bBad;
				S.Parts[p].Tris = Tri.Num() / 3;
				if (S.Parts[p].On) Kept.Append(Tri); else { bAllOn = false; ++Out.PartsOff; }
			}
			if (!bOk) { ++Out.PartsUnread; return; }
			if (!bAllOn) S.Index = MoveTemp(Kept);
		}
		TArray<TPair<int32, FXf>> PSys;   // particle systems found in the walk, read after it (their emitter object may come later)

		static FXf Rot(const FQuat4f& Q)    // rotation as an FXf (columns = turned axes)
		{
			FXf R;
			const FVector3f C[3] = {Q.RotateVector({1, 0, 0}), Q.RotateVector({0, 1, 0}), Q.RotateVector({0, 0, 1})};
			for (int c = 0; c < 3; ++c) { R.M[0][c] = C[c].X; R.M[1][c] = C[c].Y; R.M[2][c] = C[c].Z; }
			return R;
		}
		static FVector4f V4(FR& R) { const FVector3f V = R.V3(); return FVector4f(V.X, V.Y, V.Z, R.Get<float>()); }

// ---- Collision: bhk shapes, layers, joints
		// bhkCollisionObject -> rigid body -> shape tree, as triangles in model space (layouts: nif.xml, Skyrim LE/SE)
		void Collision(int32 Ref, const FXf& Node, const FString& Name)
		{
			if (Ref < 0) return;
			if (Type(Ref) != TEXT("bhkCollisionObject") && Type(Ref) != TEXT("bhkBlendCollisionObject")) { Out.HitNotes.FindOrAdd(Type(Ref))++; return; }   // phantoms (bhkSPCollisionObject...) are triggers; blend = skeleton bodies (same start, nif.xml)
			FR C = Block(Ref);
			C.Get<int32>(); C.Get<uint16>();                                   // target, flags
			const int32 Body = C.Get<int32>();
			const FString BT = Type(Body);
			if (BT != TEXT("bhkRigidBody") && BT != TEXT("bhkRigidBodyT")) { Out.HitNotes.FindOrAdd(TEXT("body ") + BT)++; return; }
			FR B = Block(Body);
			const int32 Shape = B.Get<int32>();
			const uint8 Layer = B.Get<uint8>();                                // HavokFilter: layer first, then flags + part number (byte), group (uint16) (nif.xml)
			const uint8 FilterFlags = B.Get<uint8>(); const uint16 FilterGroup = B.Get<uint16>();
			Out.HitLayers.FindOrAdd(Layer)++;
			int32 Bi = -1;
			{                                                                  // its physics (bhkRigidBodyCInfo, nif.xml Skyrim): Mass at 180 (after translation 52, rotation, velocities, inertia, centre), then
				FR P = B; P.P = 180; FNif::FBody Bd; Bd.Layer = Layer; Bd.FilterFlags = FilterFlags; Bd.Group = FilterGroup; Bd.Block = Body; Bd.Node = Name;   // damping x2, time factor, gravity factor, friction, rolling friction, restitution, max lin / ang velocity, penetration, motion system
				Bd.Mass = P.Get<float>(); Bd.LinDamp = P.Get<float>(); Bd.AngDamp = P.Get<float>();
				if (Fo) { Bd.Friction = P.Get<float>(); Bd.Restitution = P.Get<float>(); P.Skip(12); Bd.Motion = P.Get<uint8>(); }   // nif.xml bhkRigidBodyCInfo550_660 (Fallout 3 / NV): no time / gravity factor, no rolling friction; same offsets up to Mass
				else { P.Get<float>(); Bd.Gravity = P.Get<float>(); Bd.Friction = P.Get<float>(); P.Get<float>(); Bd.Restitution = P.Get<float>(); P.Skip(12); Bd.Motion = P.Get<uint8>(); }
				if (!P.bBad) Bi = Out.Bodies.Add(Bd);
			}
			// layers a walker passes through (by their nif.xml SkyrimLayer names: trigger, non-collidable, zones, picks, water...)
			static const TSet<uint8> Through = {0, 6, 7, 11, 12, 15, 16, 18, 21, 22, 23, 24, 29, 32, 34, 35, 36, 37, 38, 39, 40, 41, 42, 45, 46, 47, 48, 49, 51, 52, 53, 54};
			// Fallout 3 / NV layers (nif.xml Fallout3Layer): unidentified, spell, water, trigger, non-collidable, cloud trap, portal, acoustic space, actor / projectile zone, gas trap, avoid box, camera sphere, door detection, picks, spell explosion, null
			static const TSet<uint8> ThroughFo = {0, 7, 11, 12, 15, 16, 18, 21, 22, 23, 24, 31, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43};
			FXf Hs; Hs.S = Fo ? FNif::HavokScaleFo : FNif::HavokScale;
			FXf X = Node.Then(Hs);
			if (BT == TEXT("bhkRigidBodyT"))                                   // T bodies move and turn their shape (nif.xml)
			{
				B.P = 52;                                                      // shape, filter, world object info, entity info, rigid body info up to Translation
				const FVector4f T = V4(B), Q = V4(B);
				FXf M = Rot(FQuat4f(Q.X, Q.Y, Q.Z, Q.W)); M.T = {T.X, T.Y, T.Z};
				X = X.Then(M);
			}
			if (Bi >= 0) { Out.Bodies[Bi].At = X.T; BodyX.Add(Body, {Bi, X}); }   // the body's frame: its joints' pivots are in it
			if ((Fo ? ThroughFo : Through).Contains(Layer)) return;
			CurBody = Bi;
			HkShape(Shape, X, 0);
			CurBody = -1;
		}
		int32 CurBody = -1;                                                    // the body whose convex parts HkShape is reading
		TMap<int32, TPair<int32, FXf>> BodyX;                                  // rigid body block -> (index in Out.Bodies, its frame)
		void Hull(const FXf& X, const TArray<FVector3f>& P) { if (!Out.Bodies.IsValidIndex(CurBody)) return; TArray<FVector3f>& H = Out.Bodies[CurBody].Hulls.AddDefaulted_GetRef(); for (const FVector3f& V : P) H.Add(X.Point(V)); }
		// Joints (bhk*Constraint, nif.xml 20.2.0.7 layouts): entities A, B, priority, then the descriptor. Pivots / axes are in each
		// body's own frame (Havok units): A's are kept in model space; B's pivot is turned into model space too, as a check (Miss).
		void Joints()
		{
			for (int32 I = 0; I < Out.BlockTypes.Num(); ++I)
			{
				const FString T = Type(I);
				if (!T.StartsWith(TEXT("bhk")) || !T.EndsWith(TEXT("Constraint"))) continue;
				FR R = Block(I);
				if (R.Get<uint32>() != 2) { Out.HitNotes.FindOrAdd(T + TEXT(": not 2 bodies"))++; continue; }
				const TPair<int32, FXf>* A = BodyX.Find(R.Get<int32>()); const TPair<int32, FXf>* B = BodyX.Find(R.Get<int32>()); R.Get<uint32>();
				if (!A || !B) { Out.HitNotes.FindOrAdd(T + TEXT(": body not read"))++; continue; }
				FNif::FJoint J; J.Kind = T; J.A = A->Key; J.B = B->Key;
				auto V3 = [&](FR& Rr) { const FVector4f V = V4(Rr); return FVector3f(V.X, V.Y, V.Z); };
				FVector3f Pa, Pb, Ax;
				if (T == TEXT("bhkBreakableConstraint") || T == TEXT("bhkMalleableConstraint"))   // nif.xml bhkWrappedConstraintData / bhkMalleableConstraintCInfo: type, constraint info (16 bytes), then that kind's data; breakable: + threshold, remove when broken; malleable: + strength
				{
					static const TMap<uint32, FString> Kinds = {{0, TEXT("bhkBallAndSocketConstraint")}, {1, TEXT("bhkHingeConstraint")}, {2, TEXT("bhkLimitedHingeConstraint")}, {7, TEXT("bhkRagdollConstraint")}, {8, TEXT("bhkStiffSpringConstraint")}};
					const uint32 Ty = R.Get<uint32>(); R.Skip(16);
					const FString* K = Kinds.Find(Ty);
					if (!K) { Out.HitNotes.FindOrAdd(FString::Printf(TEXT("%s of kind %u not read"), *T, Ty))++; continue; }
					J.Kind = *K;
				}
				if (J.Kind == TEXT("bhkHingeConstraint") || J.Kind == TEXT("bhkLimitedHingeConstraint"))   // axis A, perp A1, perp A2, pivot A, axis B, perp B1, perp B2, pivot B (+ min, max, max friction)
				{
					Ax = V3(R); V3(R); V3(R); Pa = V3(R); V3(R); V3(R); V3(R); Pb = V3(R);
					if (J.Kind == TEXT("bhkLimitedHingeConstraint")) { J.Min = R.Get<float>(); J.Max = R.Get<float>(); J.Friction = R.Get<float>(); }
					J.Axis = A->Value.Dir(Ax).GetSafeNormal();
				}
				else if (J.Kind == TEXT("bhkBallAndSocketConstraint")) { Pa = V3(R); Pb = V3(R); }
				else if (J.Kind == TEXT("bhkStiffSpringConstraint")) { Pa = V3(R); Pb = V3(R); J.Max = R.Get<float>() * A->Value.S; }   // nif.xml bhkStiffSpringConstraintCInfo: pivot A, pivot B, length (Havok units: x the body frame scale, which carries HavokScaleFo)
				else if (J.Kind == TEXT("bhkRagdollConstraint"))                  // twist A, plane A, motor A, pivot A, twist B, plane B, motor B, pivot B, cone, plane min / max, twist min / max, max friction
				{
					Ax = V3(R); const FVector3f Pl = V3(R); V3(R); Pa = V3(R); V3(R); V3(R); V3(R); Pb = V3(R);
					J.Cone = R.Get<float>(); R.Get<float>(); R.Get<float>(); J.Min = R.Get<float>(); J.Max = R.Get<float>(); J.Friction = R.Get<float>();
					J.Axis = A->Value.Dir(Ax).GetSafeNormal(); J.Twist = A->Value.Dir(Pl).GetSafeNormal();
				}
				else { Out.HitNotes.FindOrAdd(TEXT("joint not read: ") + T)++; continue; }
				if (T == TEXT("bhkBreakableConstraint") && !R.bBad) { R.P = R.N - 5; J.Break = R.Get<float>(); J.bRemoveBroken = R.Get<uint8>() != 0; }   // threshold + remove flag are the block's last 5 bytes (after the wrapped kind's motor, if any)
				if (R.bBad) { Out.HitNotes.FindOrAdd(T + TEXT(" ran past its end"))++; continue; }
				J.Pivot = A->Value.Point(Pa); J.Miss = FVector3f::Dist(J.Pivot, B->Value.Point(Pb));
				Out.Joints.Add(J);
			}
		}

		void Tri(const FXf& X, const FVector3f& A, const FVector3f& B, const FVector3f& C) { Out.Hit.Append({X.Point(A), X.Point(B), X.Point(C)}); }

		void HkShape(int32 I, const FXf& X, int32 Depth)
		{
			const FString T = Type(I);
			FR R = Block(I);
			if (R.bBad || Depth > 16) { Out.HitNotes.FindOrAdd(TEXT("bad shape ref"))++; return; }
			if (T == TEXT("bhkMoppBvTreeShape")) HkShape(R.Get<int32>(), X, Depth + 1);
			else if (T == TEXT("bhkListShape") || T == TEXT("bhkConvexListShape"))
			{
				const uint32 N = R.Get<uint32>();
				TArray<int32> Kids; for (uint32 i = 0; i < N && !R.bBad; ++i) Kids.Add(R.Get<int32>());
				for (int32 K : Kids) HkShape(K, X, Depth + 1);
			}
			else if (T == TEXT("bhkConvexTransformShape") || T == TEXT("bhkTransformShape"))
			{
				const int32 Kid = R.Get<int32>();
				R.Skip(16);                                                    // material, radius, unused
				float F[16]; for (float& f : F) f = R.Get<float>();            // Matrix44 stored m11 m21 m31 m41 m12 ...
				FXf M; for (int c = 0; c < 3; ++c) for (int r = 0; r < 3; ++r) M.M[r][c] = F[c * 4 + r];
				M.T = {F[12], F[13], F[14]};
				if (M.T.IsZero() && (F[3] != 0 || F[7] != 0 || F[11] != 0)) Out.HitNotes.FindOrAdd(TEXT("transform move found in row 4"))++;   // would mean the order is the other way
				HkShape(Kid, X.Then(M), Depth + 1);
			}
			else if (T == TEXT("bhkBoxShape"))
			{
				R.Skip(16);                                                    // material, radius, unused
				const FVector3f H = R.V3();
				FVector3f P[8]; for (int i = 0; i < 8; ++i) P[i] = {i & 1 ? H.X : -H.X, i & 2 ? H.Y : -H.Y, i & 4 ? H.Z : -H.Z};
				static const int F[12][3] = {{0,1,3},{0,3,2},{4,6,7},{4,7,5},{0,4,5},{0,5,1},{2,3,7},{2,7,6},{0,2,6},{0,6,4},{1,5,7},{1,7,3}};
				for (const auto& f : F) Tri(X, P[f[0]], P[f[1]], P[f[2]]);
				Hull(X, TArray<FVector3f>(P, 8));
				if (Out.Bodies.IsValidIndex(CurBody)) { FNif::FPrim& Pm = Out.Bodies[CurBody].Prims.AddDefaulted_GetRef(); Pm.Kind = 2; Pm.Half = H; Pm.Frame = ToXf(X); }
			}
			else if (T == TEXT("bhkConvexVerticesShape"))
			{
				R.Skip(8 + 24);                                                // material, radius, two properties
				TArray<FVector3f> V; const uint32 NV = R.Get<uint32>();
				for (uint32 i = 0; i < NV && !R.bBad; ++i) { const FVector4f P = V4(R); V.Add({P.X, P.Y, P.Z}); }
				const uint32 NP = R.Get<uint32>();
				float Ext = 0; for (const FVector3f& P : V) Ext = FMath::Max(Ext, P.GetAbsMax());
				Hull(X, V);
				const int32 HitStart = Out.Hit.Num();
				TMap<uint64, int32> Edges; int32 Thin = 0;                    // check: every hull edge on exactly 2 faces = the faces found close the hull
				for (uint32 i = 0; i < NP && !R.bBad; ++i)                     // each half space = one face: its points sorted round, then a fan
				{
					const FVector4f Pl = V4(R); const FVector3f N(Pl.X, Pl.Y, Pl.Z);
					TArray<int32> On; for (int32 v = 0; v < V.Num(); ++v) if (FMath::Abs(FVector3f::DotProduct(N, V[v]) + Pl.W) < 1e-3f * Ext + 1e-5f) On.Add(v);
					if (On.Num() < 3) { ++Thin; continue; }
					FVector3f Mid = FVector3f::ZeroVector; for (int32 v : On) Mid += V[v]; Mid /= On.Num();
					const FVector3f U = (V[On[0]] - Mid).GetSafeNormal(), W = FVector3f::CrossProduct(N, U);
					auto Ang = [&](int32 a) { return FMath::Atan2(FVector3f::DotProduct(V[a] - Mid, W), FVector3f::DotProduct(V[a] - Mid, U)); };
					On.Sort([&](int32 a, int32 b) { return Ang(a) < Ang(b); });
					for (int32 k = 2; k < On.Num(); ++k) Tri(X, V[On[0]], V[On[k - 1]], V[On[k]]);
					for (int32 k = 0; k < On.Num(); ++k) { const int32 a = On[k], b = On[(k + 1) % On.Num()]; Edges.FindOrAdd(uint64(FMath::Min(a, b)) << 32 | uint32(FMath::Max(a, b)))++; }
				}
				int32 Open = 0; for (const TPair<uint64, int32>& E : Edges) if (E.Value != 2) ++Open;
				// a plane touching under 3 points is an extra (bevel) plane Havok keeps for its own tests, not a face, when the faces found close the hull
				if (Thin && !Open) Out.HitNotes.FindOrAdd(TEXT("convex extra plane (under 3 points; the hull's faces close it)")) += Thin;
				if (Open && V.Num() <= 128)                                    // the planes miss faces: the hull from the points themselves (every triangle with all points on one side)
				{
					Out.Hit.SetNum(HitStart);
					const float Eps = 1e-3f * Ext + 1e-5f; int32 Faces = 0;
					for (int32 a = 0; a < V.Num(); ++a) for (int32 b = a + 1; b < V.Num(); ++b) for (int32 c = b + 1; c < V.Num(); ++c)
					{
						const FVector3f N = FVector3f::CrossProduct(V[b] - V[a], V[c] - V[a]);
						if (N.SizeSquared() < Eps * Eps * 1e-2f) continue;
						const FVector3f Nn = N.GetSafeNormal(); bool bPos = false, bNeg = false;
						for (int32 p = 0; p < V.Num() && !(bPos && bNeg); ++p) { const float D = FVector3f::DotProduct(Nn, V[p] - V[a]); bPos |= D > Eps; bNeg |= D < -Eps; }
						if (bPos && bNeg) continue;
						if (bPos) Tri(X, V[a], V[c], V[b]); else Tri(X, V[a], V[b], V[c]);   // outward: all points behind the face
						++Faces;
					}
					Out.HitNotes.FindOrAdd(TEXT("convex hull rebuilt from its points (its planes missed faces)"))++;
				}
				else if (Open) Out.HitNotes.FindOrAdd(TEXT("convex hull NOT closed (over 128 points: faces from its planes kept)"))++;
			}
			else if (T == TEXT("bhkCapsuleShape") || T == TEXT("bhkSphereShape") || T == TEXT("bhkCylinderShape"))    // as an 8-sided tube with pointed ends (sphere: a zero-length tube; cylinder: flat ends)
			{
				R.Get<uint32>();
				float Rad = R.Get<float>();
				FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector;
				if (T == TEXT("bhkCapsuleShape")) { R.Skip(8); A = R.V3(); Rad = R.Get<float>(); B = R.V3(); }
				if (T == TEXT("bhkCylinderShape")) { R.Skip(8); const FVector4f Va = V4(R), Vb = V4(R); A = {Va.X, Va.Y, Va.Z}; B = {Vb.X, Vb.Y, Vb.Z}; Rad = R.Get<float>(); R.Skip(12); }   // nif.xml: unused, vertex A / B (Vector4), cylinder radius, unused
				if (Out.Bodies.IsValidIndex(CurBody)) { FNif::FPrim& Pm = Out.Bodies[CurBody].Prims.AddDefaulted_GetRef(); Pm.Kind = T == TEXT("bhkCapsuleShape") ? 0 : T == TEXT("bhkSphereShape") ? 1 : 3; Pm.A = X.Point(A); Pm.B = X.Point(B); Pm.Radius = Rad * X.S; }   // game units: the body's frame carries the Havok scale
				FVector3f Ax = B - A; if (Ax.IsNearlyZero()) Ax = FVector3f::UpVector; Ax.Normalize();
				FVector3f U = FVector3f::CrossProduct(Ax, FMath::Abs(Ax.Z) < 0.9f ? FVector3f::UpVector : FVector3f::ForwardVector).GetSafeNormal();
				const FVector3f W = FVector3f::CrossProduct(Ax, U);
				const float Tip = T == TEXT("bhkCylinderShape") ? 0.f : Rad;
				const FVector3f TipA = A - Ax * Tip, TipB = B + Ax * Tip;
				{ TArray<FVector3f> Hp = {TipA, TipB}; for (int k = 0; k < 8; ++k) { const FVector3f D0 = (U * FMath::Cos(k * UE_PI / 4) + W * FMath::Sin(k * UE_PI / 4)) * Rad; Hp.Add(A + D0); Hp.Add(B + D0); } Hull(X, Hp); }   // its convex part: the same 8-sided tube
				for (int k = 0; k < 8; ++k)
				{
					const float a0 = k * UE_PI / 4, a1 = (k + 1) * UE_PI / 4;
					const FVector3f D0 = (U * FMath::Cos(a0) + W * FMath::Sin(a0)) * Rad, D1 = (U * FMath::Cos(a1) + W * FMath::Sin(a1)) * Rad;
					Tri(X, A + D0, B + D0, B + D1); Tri(X, A + D0, B + D1, A + D1);
					Tri(X, TipA, A + D1, A + D0); Tri(X, TipB, B + D0, B + D1);
				}
			}
			else if (T == TEXT("bhkCompressedMeshShape")) { R.P = 52; Cms(R.Get<int32>(), X); }
			else if (T == TEXT("bhkPackedNiTriStripsShape")) { R.P = 52; Packed(R.Get<int32>(), X); }
			// from NifSkope src/gl/glnode.cpp drawHvkShape (BSD-3), used and edited: may differ from the source; checked against the game's files (DumpRefs -Models= collision / model size).
			// NifSkope draws these strips at 1/7 of the Havok-scaled frame (other shapes x10 there): the points are game units, not Havok units.
			else if (T == TEXT("bhkNiTriStripsShape"))
			{
				R.Skip(4 + 4 + 20 + 4 + 16);                                   // material, radius, unused, grow by, scale
				TArray<int32> Data; const uint32 N = R.Get<uint32>(); for (uint32 i = 0; i < N && !R.bBad; ++i) Data.Add(R.Get<int32>());
				R.Skip(int64(R.Get<uint32>()) * 4);                            // havok filters
				FXf G = X; G.S /= Fo ? FNif::HavokScaleFo : FNif::HavokScale;
				for (int32 Dr : Data)
				{
					FNifShape Tmp;
					if (!GeometryData(Dr, G, Tmp)) { Out.HitNotes.FindOrAdd(TEXT("bhkNiTriStripsShape data not read"))++; continue; }
					for (int32 t = 0; t + 2 < Tmp.Index.Num(); t += 3) if (FMath::Max3(Tmp.Index[t], Tmp.Index[t + 1], Tmp.Index[t + 2]) < uint32(Tmp.Pos.Num())) Out.Hit.Append({Tmp.Pos[Tmp.Index[t]], Tmp.Pos[Tmp.Index[t + 1]], Tmp.Pos[Tmp.Index[t + 2]]});
				}
				if (R.P != R.N) Out.HitNotes.FindOrAdd(TEXT("bhkNiTriStripsShape size"))++;
			}
			else Out.HitNotes.FindOrAdd(T)++;                                  // spheres, capsules, ... not read yet
			if (R.bBad) Out.HitNotes.FindOrAdd(T + TEXT(" ran past its end"))++;
		}

		void Packed(int32 I, const FXf& X)    // hkPackedNiTriStripsData: triangles + points (Skyrim LE)
		{
			FR R = Block(I);
			TArray<uint16> Ix; const uint32 NT = R.Get<uint32>();
			for (uint32 t = 0; t < NT && !R.bBad; ++t) { for (int k = 0; k < 3; ++k) Ix.Add(R.Get<uint16>()); R.Get<uint16>(); }   // triangle + welding
			const uint32 NV = R.Get<uint32>(); const bool bHalf = R.Get<uint8>() != 0;
			TArray<FVector3f> V;
			for (uint32 v = 0; v < NV && !R.bBad; ++v)
				if (bHalf) { FFloat16 H[3]; for (FFloat16& h : H) { const uint16 b = R.Get<uint16>(); FMemory::Memcpy(&h, &b, 2); } V.Add({H[0].GetFloat(), H[1].GetFloat(), H[2].GetFloat()}); }
				else V.Add(R.V3());
			for (int32 t = 0; t + 2 < Ix.Num(); t += 3)
				if (Ix[t] < V.Num() && Ix[t + 1] < V.Num() && Ix[t + 2] < V.Num()) Tri(X, V[Ix[t]], V[Ix[t + 1]], V[Ix[t + 2]]);
			if (R.bBad) Out.HitNotes.FindOrAdd(TEXT("hkPackedNiTriStripsData ran past its end"))++;
		}

		void Cms(int32 I, const FXf& X)    // bhkCompressedMeshShapeData (Skyrim SE): chunks of points (offset + n/1000) + big triangles
		{
			FR R = Block(I);
			R.Skip(16 + 4 + 32 + 2);                                           // bits/masks, error, AABB, welding + material type
			for (int k = 0; k < 3; ++k) R.Skip(int64(R.Get<uint32>()) * 4);   // materials 32/16/8 (unused)
			R.Skip(int64(R.Get<uint32>()) * 8);                                // chunk materials
			R.Get<uint32>();                                                   // named materials
			TArray<FXf> Tf; const uint32 NT = R.Get<uint32>();
			for (uint32 i = 0; i < NT && !R.bBad; ++i) { const FVector4f T = V4(R), Q = V4(R); FXf M = Rot(FQuat4f(Q.X, Q.Y, Q.Z, Q.W)); M.T = {T.X, T.Y, T.Z}; Tf.Add(M); }
			TArray<FVector3f> Big; const uint32 NB = R.Get<uint32>();
			for (uint32 i = 0; i < NB && !R.bBad; ++i) { const FVector4f P = V4(R); Big.Add({P.X, P.Y, P.Z}); }
			const uint32 NBT = R.Get<uint32>();
			for (uint32 i = 0; i < NBT && !R.bBad; ++i)
			{
				const uint16 A = R.Get<uint16>(), B = R.Get<uint16>(), C = R.Get<uint16>(); R.Skip(6);   // + material, welding
				if (A < Big.Num() && B < Big.Num() && C < Big.Num()) Tri(X, Big[A], Big[B], Big[C]);
			}
			const uint32 NC = R.Get<uint32>();
			for (uint32 c = 0; c < NC && !R.bBad; ++c)
			{
				const FVector4f Off = V4(R); R.Get<uint32>(); R.Get<uint16>();   // + material index, reference
				const uint16 Ti = R.Get<uint16>();
				const FXf CX = Ti < Tf.Num() ? X.Then(Tf[Ti]) : X;
				TArray<FVector3f> V; const uint32 NV = R.Get<uint32>() / 3;
				for (uint32 v = 0; v < NV && !R.bBad; ++v) { const float a = R.Get<uint16>(), b = R.Get<uint16>(), d = R.Get<uint16>(); V.Add(FVector3f(Off.X, Off.Y, Off.Z) + FVector3f(a, b, d) / 1000.f); }
				TArray<uint16> Ix; const uint32 NI = R.Get<uint32>(); for (uint32 i = 0; i < NI && !R.bBad; ++i) Ix.Add(R.Get<uint16>());
				TArray<uint16> St; const uint32 NS = R.Get<uint32>(); for (uint32 i = 0; i < NS && !R.bBad; ++i) St.Add(R.Get<uint16>());
				R.Skip(int64(R.Get<uint32>()) * 2);                            // welding
				auto Ok = [&](int32 k) { return Ix[k] < V.Num(); };
				int32 P = 0;
				for (uint16 L : St)                                            // strips first, then plain triangles
				{
					for (int32 k = 2; k < L && P + k < Ix.Num(); ++k)
						if (Ok(P + k - 2) && Ok(P + k - 1) && Ok(P + k)) Tri(CX, V[Ix[P + k - 2]], V[Ix[P + k - 1]], V[Ix[P + k]]);
					P += L;
				}
				for (; P + 2 < Ix.Num(); P += 3)
					if (Ok(P) && Ok(P + 1) && Ok(P + 2)) Tri(CX, V[Ix[P]], V[Ix[P + 1]], V[Ix[P + 2]]);
			}
			if (R.bBad) Out.HitNotes.FindOrAdd(TEXT("bhkCompressedMeshShapeData ran past its end"))++;
		}

		TArray<int32> LastExtras;   // extra data refs of the last AVObject read
		FXf AVObject(FR& R, const FString& T, FString* Name_)
		{
			LastCtrl = ObjectNET(R, T, Name_, &LastExtras);
			LastFlags = Bs > 26 ? R.Get<uint32>() : uint32(R.Get<uint16>());     // flags (bsver > 26: 32 bit)
			FXf X; X.T = R.V3();
			for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) X.M[r][c] = R.Get<float>();   // row by row, as OpenMW reads it (nif.xml's m11 m21 m31 names mislead)
			X.S = R.Get<float>();
			LastProps.Reset();
			if (Bs <= 34) { const uint32 NP = R.Get<uint32>(); for (uint32 p = 0; p < NP && !R.bBad; ++p) LastProps.Add(R.Get<int32>()); }   // Fallout 3 / NV: rendering properties hang on the object (nif.xml NiAVObject, bsver <= 34; no velocity in 20.2.0.7)
			LastCollision = R.Get<int32>();                                    // collision object
			return X;
		}

// ---- Shaders, alpha, shader controllers
		void Shader(int32 Ref, FNifShape& S)
		{
			S.Shader = Type(Ref);
			FR R = Block(Ref);
			if (R.bBad) return;
			const int32 Ctrl = ObjectNET(R, S.Shader);
			if (S.Shader == TEXT("BSLightingShaderProperty"))
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				FR T = Block(R.Get<int32>());
				if (!T.bBad) { const uint32 C = T.Get<uint32>(); for (uint32 i = 0; i < C && !T.bBad; ++i) S.Textures.Add(T.Sized()); }
				S.LightType = LastShaderType;                                  // nif.xml: emissive colour (3 floats), emissive multiple
				S.Emit.R = R.Get<float>(); S.Emit.G = R.Get<float>(); S.Emit.B = R.Get<float>(); S.EmitMult = R.Get<float>();
				R.Get<uint32>(); S.MatAlpha = R.Get<float>(); R.Get<float>();     // texture clamp mode, alpha, refraction strength
				S.Gloss = R.Get<float>();
				S.SpecColor.R = R.Get<float>(); S.SpecColor.G = R.Get<float>(); S.SpecColor.B = R.Get<float>(); S.SpecStrength = R.Get<float>();
				S.Effect1 = R.Get<float>(); S.Effect2 = R.Get<float>();
				if (S.LightType == 1 || S.LightType == 16) S.EnvScale = R.Get<float>();          // env map scale / eye cubemap scale
				else if (S.LightType == 5 || S.LightType == 6) { S.TypeTint.R = R.Get<float>(); S.TypeTint.G = R.Get<float>(); S.TypeTint.B = R.Get<float>(); }
				else if (S.LightType == 7) { S.ParallaxPasses = R.Get<float>(); S.ParallaxScale = R.Get<float>(); }
				else if (S.LightType == 11) { R.Get<float>(); R.Get<float>(); R.Get<float>(); R.Get<float>(); S.EnvScale = R.Get<float>(); }   // thickness, refraction, inner U/V scale, env strength
			}
			else if (S.Shader == TEXT("BSSkyShaderProperty"))                // nif.xml: flags, UV offset / scale, source texture, sky object type
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				S.Textures.Add(R.Sized()); S.SkyType = int32(R.Get<uint32>());
			}
			else if (S.Shader == TEXT("BSEffectShaderProperty"))
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				S.Textures.Add(R.Sized());                                     // source texture
				R.Skip(1); S.LightInfluence = R.Get<uint8>(); R.Skip(2);           // clamp mode, lighting influence (0..255), env map min LOD, unused
				for (float& F : S.Falloff) F = R.Get<float>();
				S.BaseColor = R.C4();
				S.BaseScale = R.Get<float>(); S.SoftDepth = R.Get<float>();
				S.Textures.Add(R.Sized());                                     // greyscale (palette) texture
			}
			if (S.Shader == TEXT("BSLightingShaderProperty") || S.Shader == TEXT("BSEffectShaderProperty")) ShaderTracks(Ctrl, S);
		}
		// A shader / alpha controller (nif.xml NiTimeController 26 bytes, NiSingleInterpController interpolator, + Controlled Variable): the keys it plays
		// by itself (its own NiFloat / NiPoint3 interpolator) or in the model's looping sequence; false when only a sequence a script starts drives it.
		bool CtrlTrack(int32 C, FNifTrack& Tr, uint32& Var, bool bVar)
		{
			FR K = Block(C); K.Get<int32>();
			const uint16 Fl = K.Get<uint16>(); Tr.Freq = K.Get<float>(); Tr.Phase = K.Get<float>(); Tr.Start = K.Get<float>(); Tr.Stop = K.Get<float>(); K.Get<int32>();
			Tr.Cycle = (Fl >> 1) & 3;
			int32 Interp = K.Get<int32>();
			Var = bVar ? K.Get<uint32>() : 0;
			Ends(K, Type(C));
			if (Type(Interp) != TEXT("NiFloatInterpolator") && Type(Interp) != TEXT("NiPoint3Interpolator"))
			{
				LoopBlocks(); Interp = -1;
				for (const FBlockOfSeq& B : Loop) if (B.Ctrl == C) { Interp = B.Ref; Tr.Start = LoopStart; Tr.Stop = LoopStop; Tr.Freq = LoopFreq; Tr.Phase = 0; Tr.Cycle = 0; }
				if (Interp < 0) { Note(TEXT("shader controller: only in a sequence a script plays")); return false; }
			}
			const bool bP3 = Type(Interp) == TEXT("NiPoint3Interpolator");
			if (!bP3 && Type(Interp) != TEXT("NiFloatInterpolator")) { Note(TEXT("shader controller interpolator ") + Type(Interp)); return false; }
			FR I = Block(Interp);
			const FVector3f Pose = bP3 ? I.V3() : FVector3f(I.Get<float>(), 0, 0);
			const int32 Data = I.Get<int32>();
			Ends(I, Type(Interp));
			if (Data >= 0)                                                     // NiFloatData / NiPosData: KeyGroup (count, key type, keys; quadratic + 2 tangents, TBC + 3 floats)
			{
				FR D = Block(Data);
				const uint32 N = D.Get<uint32>(); const uint32 KT = N ? D.Get<uint32>() : 0;
				const int64 More = bP3 ? (KT == 2 ? 24 : KT == 3 ? 12 : 0) : (KT == 2 ? 8 : KT == 3 ? 12 : 0);
				for (uint32 k = 0; k < N && !D.bBad; ++k) { const float t = D.Get<float>(); const FVector3f V = bP3 ? D.V3() : FVector3f(D.Get<float>(), 0, 0); Tr.Keys.Add(FVector4f(t, V.X, V.Y, V.Z)); D.Skip(More); }
				Ends(D, Type(Data));
			}
			if (Tr.Keys.IsEmpty() && FMath::Abs(Pose.X) < 1e30f) Tr.Keys.Add(FVector4f(0, Pose.X, Pose.Y, Pose.Z));   // no keys: its pose value
			return Tr.Keys.Num() > 0;
		}
		// Lit / effect shader controllers -> tracks (nif.xml LightingShaderControlledFloat / Color, EffectShaderControlledVariable / Color).
		// U / V offset keys become a scroll speed (first to last key, x frequency) as the material slides UVs by UVSpeed.
		void ShaderTracks(int32 Ctrl, FNifShape& S)
		{
			const bool bLit = S.Shader == TEXT("BSLightingShaderProperty");
			static const TMap<uint32, FString> LitF = {{0, TEXT("Refraction")}, {8, TEXT("EnvScale")}, {9, TEXT("Gloss")}, {10, TEXT("SpecStrength")}, {11, TEXT("EmitMult")}, {12, TEXT("Alpha")}, {20, TEXT("UOffset")}, {21, TEXT("UScale")}, {22, TEXT("VOffset")}, {23, TEXT("VScale")}};
			static const TMap<uint32, FString> LitC = {{0, TEXT("SpecColor")}, {1, TEXT("EmitColor")}};
			static const TMap<uint32, FString> EffF = {{0, TEXT("EmitMult")}, {1, TEXT("FalloffStartAngle")}, {2, TEXT("FalloffStopAngle")}, {3, TEXT("FalloffStartOpacity")}, {4, TEXT("FalloffStopOpacity")}, {5, TEXT("Alpha")}, {6, TEXT("UOffset")}, {7, TEXT("UScale")}, {8, TEXT("VOffset")}, {9, TEXT("VScale")}};
			static const TMap<uint32, FString> EffC = {{0, TEXT("EmitColor")}};
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)
			{
				const FString CT = Type(c); const int32 Me = c;
				{ FR K = Block(c); c = K.Get<int32>(); }                       // next controller
				const TMap<uint32, FString>* Names = CT == TEXT("BSLightingShaderPropertyFloatController") ? &LitF : CT == TEXT("BSLightingShaderPropertyColorController") ? &LitC
					: CT == TEXT("BSEffectShaderPropertyFloatController") ? &EffF : CT == TEXT("BSEffectShaderPropertyColorController") ? &EffC : nullptr;
				if (!Names || (bLit != CT.StartsWith(TEXT("BSLighting")))) continue;
				FNifTrack Tr; uint32 Var = 0;
				if (!CtrlTrack(Me, Tr, Var, true)) continue;
				const FString* V = Names->Find(Var);
				if (!V) { Note(FString::Printf(TEXT("%s: controlled variable %u (no name in nif.xml)"), *CT, Var)); continue; }
				Tr.Var = *V;
				if ((Tr.Var == TEXT("UOffset") || Tr.Var == TEXT("VOffset")) && Tr.Keys.Num() >= 2)
				{
					const FVector4f& A = Tr.Keys[0]; const FVector4f& B = Tr.Keys.Last();
					if (B.X > A.X) (Tr.Var == TEXT("UOffset") ? S.UVSpeed.X : S.UVSpeed.Y) = (B.Y - A.Y) / (B.X - A.X) * Tr.Freq;
					continue;
				}
				S.Tracks.Add(MoveTemp(Tr));
			}
		}
		void Alpha(int32 Ref, FNifShape& S)
		{
			if (Type(Ref) != TEXT("NiAlphaProperty")) return;
			FR R = Block(Ref);
			const int32 Ctrl = ObjectNET(R, TEXT(""));
			S.AlphaFlags = R.Get<uint16>(); S.AlphaThreshold = R.Get<uint8>(); S.bAlpha = !R.bBad;
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)                  // BSNiAlphaPropertyTestRefController: the alpha-test threshold (0..255) animated
			{
				const int32 Me = c; { FR K = Block(c); c = K.Get<int32>(); }
				if (Type(Me) != TEXT("BSNiAlphaPropertyTestRefController")) continue;
				FNifTrack Tr; uint32 Var = 0;
				if (CtrlTrack(Me, Tr, Var, false)) { Tr.Var = TEXT("AlphaRef"); S.Tracks.Add(MoveTemp(Tr)); }
			}
		}

// ---- Geometry: points, triangles, UVs, render properties
		bool TriShape(FR& R, const FXf& InX, FNifShape& S, bool bDynamic)    // BSTriShape and its children (SSE)
		{
			const FVector3f Center = R.V3(); const float Radius = R.Get<float>();   // bounding sphere (part's own space)
			const int32 Skin = R.Get<int32>();
			S.bSkinned = Skin >= 0;
			LastSkin = Skin;
			const FXf X = S.bSkinned ? FXf() : InX;                            // skinned: raw points, placed by their bones after the walk (Skinning)
			const int32 Sh = R.Get<int32>(), Al = R.Get<int32>();
			const uint64 Desc = R.Get<uint64>();
			const uint32 Tris = Bs >= 130 ? R.Get<uint32>() : R.Get<uint16>();
			const uint32 Verts = R.Get<uint16>();
			const uint32 DataSize = R.Get<uint32>();
			const uint32 Stride = uint32(Desc & 0xF) * 4;
			if (DataSize && DataSize != Stride * Verts + 6 * Tris) return false;   // size check from the header fields
			if (DataSize)
			{
				const int64 Base = R.P;
				R.Skip(int64(Stride) * Verts);
				if (R.bBad) return false;
				Points(R.D + Base, Verts, Desc, X, Center, Radius, S);
				for (uint32 t = 0; t < Tris * 3 && !R.bBad; ++t) S.Index.Add(R.Get<uint16>());
			}
			else if (S.bSkinned && !SkinPoints(Skin, X, Center, Radius, S)) return false;
			if (Bs == 100 && R.Get<uint32>()) R.Skip(int64(Verts) * 12 + int64(Tris) * 6);   // SSE particle data (half-float points + normals, triangles)
			if (bDynamic)                                                      // BSDynamicTriShape (FaceGen heads): the real points, Vector4 each
			{
				if (R.Get<uint32>() != Verts * 16 || R.bBad) { Why = TEXT("dynamic data size"); return false; }
				S.Pos.Reset(); S.Outside = 0;
				for (uint32 v = 0; v < Verts && !R.bBad; ++v)
				{
					const FVector3f P = R.V3(); R.Get<float>();
					if (FVector3f::Dist(P, Center) > Radius * 1.01f + 0.01f) ++S.Outside;
					S.Pos.Add(X.Point(P));
				}
			}
			Shader(Sh, S); Alpha(Al, S);
			return !R.bBad;
		}

		void Points(const uint8* Base, uint32 Verts, uint64 Desc, const FXf& X, const FVector3f& Center, float Radius, FNifShape& S)    // BSVertexDataSSE
		{
			const uint32 Attr = uint32(Desc >> 44), Stride = uint32(Desc & 0xF) * 4;
			const uint32 OUV = uint32(Desc >> 8 & 0xF) * 4, ONrm = uint32(Desc >> 16 & 0xF) * 4, OCol = uint32(Desc >> 24 & 0xF) * 4;
			for (uint32 v = 0; v < Verts; ++v)
			{
				const uint8* V = Base + int64(v) * Stride;
				float P[3]; FMemory::Memcpy(P, V, 12);                        // SSE: full float position
				if (FVector3f::Dist({P[0], P[1], P[2]}, Center) > Radius * 1.01f + 0.01f) ++S.Outside;
				S.Pos.Add(X.Point({P[0], P[1], P[2]}));
				if (Attr & 0x2) { FFloat16 U, W; FMemory::Memcpy(&U, V + OUV, 2); FMemory::Memcpy(&W, V + OUV + 2, 2); S.UV.Add({U.GetFloat(), W.GetFloat()}); }
				if (Attr & 0x8) { const uint8* N = V + ONrm; S.Normal.Add(X.Dir({N[0] / 255.f * 2 - 1, N[1] / 255.f * 2 - 1, N[2] / 255.f * 2 - 1}).GetSafeNormal()); }
				if (Attr & 0x20) { const uint8* C = V + OCol; S.Color.Add(FColor(C[0], C[1], C[2], C[3])); }
			}
		}

		// SSE skinned parts (tree branches, NPCs): the points live in NiSkinPartition (nif.xml NiSkinPartition + SkinPartition),
		// drawn in the pose the file stores them (no bones moved yet).
		bool SkinPoints(int32 Skin, const FXf& X, const FVector3f& Center, float Radius, FNifShape& S)
		{
			FR I = Block(Skin);
			I.Get<int32>();                                                    // NiSkinData
			const int32 Part = I.Get<int32>();
			if (I.bBad || Type(Part) != TEXT("NiSkinPartition")) { Why = TEXT("no skin partition"); return false; }
			FR P = Block(Part);
			const uint32 NP = P.Get<uint32>(), SkinBytes = P.Get<uint32>(), VSize = P.Get<uint32>();
			const uint64 Desc = P.Get<uint64>();
			if (VSize == 0 || VSize != uint32(Desc & 0xF) * 4 || SkinBytes % VSize) { Why = TEXT("skin vertex size"); return false; }
			const uint32 Verts = SkinBytes / VSize;
			const int64 Base = P.P;
			P.Skip(SkinBytes);
			if (P.bBad) { Why = TEXT("skin data cut short"); return false; }
			Points(P.D + Base, Verts, Desc, X, Center, Radius, S);
			for (uint32 p = 0; p < NP && !P.bBad; ++p)                         // each partition: triangles in its own numbering, mapped back by the vertex map
			{
				const uint16 NV = P.Get<uint16>(), NT = P.Get<uint16>(), NB = P.Get<uint16>(), NS = P.Get<uint16>(), NW = P.Get<uint16>();
				P.Skip(int64(NB) * 2);                                         // bones
				TArray<uint16> Map;
				if (P.Get<uint8>()) for (uint16 v = 0; v < NV; ++v) Map.Add(P.Get<uint16>());
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW * 4);                // weights
				TArray<uint16> Len; for (uint16 s = 0; s < NS; ++s) Len.Add(P.Get<uint16>());
				TArray<uint16> Tri;
				if (P.Get<uint8>())
				{
					if (NS) for (uint16 L : Len) P.Skip(int64(L) * 2);       // strips: not used by SSE (Triangles Copy below has them)
					else for (uint32 t = 0; t < uint32(NT) * 3; ++t) Tri.Add(P.Get<uint16>());
				}
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW);                    // bone indices
				P.Get<uint8>(); P.Get<uint8>(); P.Get<uint64>();               // LOD level, global VB, vertex desc
				TArray<uint16> Copy; for (uint32 t = 0; t < uint32(NT) * 3; ++t) Copy.Add(P.Get<uint16>());
				const bool bGlobal = !Copy.ContainsByPredicate([Verts](uint16 i) { return i >= Verts; });
				if (bGlobal) S.Index.Append(Copy);                             // Triangles Copy: already in the shared point list
				else for (uint16 i : Tri) S.Index.Add(i < Map.Num() ? Map[i] : 0xFFFF);
				++(bGlobal ? Out.SkinCopy : Out.SkinMapped);
			}
			if (P.bBad) { Why = TEXT("skin partition cut short"); return false; }
			return true;
		}

		bool Geometry(FR& R, const FXf& X, FNifShape& S)    // NiTriShape / NiTriStrips / BSLODTriShape (NiGeometry + data block)
		{
			const int32 Data = R.Get<int32>();
			S.bSkinned = R.Get<int32>() >= 0;
			R.Skip(int64(R.Get<uint32>()) * 4); R.Get<int32>(); R.Get<uint8>();   // material data
			const int32 Sh = R.Get<int32>(), Al = R.Get<int32>();
			if (R.bBad) return false;
			if (!GeometryData(Data, X, S)) return false;
			Shader(Sh, S); Alpha(Al, S);
			return true;
		}
		// @fnv 0x00a80bf0 (NiGeometry::LoadBinary: data + skin links, material data, dirty flag; checked on nif.xml 20.2.0.7). Shader / alpha come from the property list (FoProps), not refs here.
		bool FoGeometry(FR& R, const FXf& InX, FNifShape& S)
		{
			const int32 Data = R.Get<int32>(), Skin = R.Get<int32>();
			S.bSkinned = Skin >= 0; LastSkin = Skin;
			R.Skip(int64(R.Get<uint32>()) * 8); R.Get<int32>(); R.Get<uint8>();   // material data: names + extra data per material, active material, needs-update
			if (R.bBad) { Why = TEXT("geometry fields cut short"); return false; }
			const FXf X = S.bSkinned ? FXf() : InX;                            // skinned: raw points, placed by their bones after the walk (Skinning)
			if (!GeometryData(Data, X, S)) return false;
			FoProps(S);
			return true;
		}
		FString SourceName(int32 Ref)    // NiSourceTexture: external file name
		{
			if (Type(Ref) != TEXT("NiSourceTexture")) return FString();
			FR R = Block(Ref); ObjectNET(R, TEXT(""));
			const uint8 Ext = R.Get<uint8>();
			return Ext ? Name(R.Get<uint32>()) : FString();
		}
		// @fnv 0x00BA88D0 (BSShaderTextureSet::LoadBinary: count, then one stream string each)
		void TextureSet(int32 Ref, FNifShape& S)
		{
			FR T = Block(Ref);
			if (T.bBad) return;
			const uint32 C = T.Get<uint32>();
			for (uint32 i = 0; i < C && !T.bBad; ++i) S.Textures.Add(T.Sized());
			Ends(T, TEXT("BSShaderTextureSet"));
		}
		// Fallout 3 / NV rendering properties of a shape: its own list and those of the nodes above it (nif.xml NiAVObject Properties), inner ones win.
		void FoProps(FNifShape& S)
		{
			for (int32 Ref : PropStack)
			{
				const FString T = Type(Ref);
				if (T != TEXT("NiAlphaProperty") && T != TEXT("NiStencilProperty") && T != TEXT("NiMaterialProperty") && T != TEXT("NiTexturingProperty") && !T.StartsWith(TEXT("BSShader")) && !T.EndsWith(TEXT("ShaderProperty"))) continue;   // NiVertexColor / NiZBuffer / NiSpecular / NiWireframe / NiDither: render states, not opened (counted as skipped)
				FR R = Block(Ref);
				if (R.bBad) continue;
				if (T == TEXT("NiAlphaProperty")) { Alpha(Ref, S); continue; }
				if (T == TEXT("NiStencilProperty"))                            // flags: draw mode in bits 10..11 (3 = both sides)
				{
					ObjectNET(R, T); const uint16 F = R.Get<uint16>(); R.Skip(8);
					S.bTwoSided = ((F >> 10) & 3) == 3; Ends(R, T); continue;
				}
				if (T == TEXT("NiMaterialProperty"))                           // specular, emissive, glossiness, alpha, emissive multiple (no ambient / diffuse at bsver >= 26)
				{
					ObjectNET(R, T);
					if (Bs < 26) R.Skip(24);                                   // ambient + diffuse colours (older streams only)
					S.SpecColor.R = R.Get<float>(); S.SpecColor.G = R.Get<float>(); S.SpecColor.B = R.Get<float>(); S.SpecStrength = 1;
					S.Emit.R = R.Get<float>(); S.Emit.G = R.Get<float>(); S.Emit.B = R.Get<float>();
					S.Gloss = R.Get<float>(); S.MatAlpha = R.Get<float>();
					if (Bs > 21) S.EmitMult = R.Get<float>();
					Ends(R, T); continue;
				}
				if (T == TEXT("NiTexturingProperty"))
				{
					ObjectNET(R, T); R.Get<uint16>();                          // flags
					const uint32 Count = R.Get<uint32>();
					FString Slot[6];                                           // diffuse, normal, glow, height (others read to stay in step)
					auto Desc = [&]() { const int32 Src = R.Get<int32>(); R.Get<uint16>(); if (R.Get<uint8>()) R.Skip(8 + 8 + 4 + 4 + 8); return SourceName(Src); };   // TexDesc: source, flags, texture transform
					for (int k = 0; k < 5; ++k) if (R.Get<uint8>()) { const FString N = Desc(); if (k == 0) Slot[0] = N; else if (k == 4) Slot[2] = N; }   // base, dark, detail, gloss, glow
					if (Count > 5 && R.Get<uint8>()) { Desc(); R.Skip(8 + 16); }                                   // bump: map, luma scale + offset, matrix
					if (Count > 6 && R.Get<uint8>()) Slot[1] = Desc();                                             // normal
					if (Count > 7 && R.Get<uint8>()) { Slot[3] = Desc(); R.Get<float>(); }                         // parallax + offset
					for (uint32 k = 8; k < 12; ++k) if (Count > k && R.Get<uint8>()) Desc();                       // decals
					const uint32 NSh = R.Get<uint32>();
					for (uint32 k = 0; k < NSh && !R.bBad; ++k) if (R.Get<uint8>()) { Desc(); R.Get<uint32>(); }   // shader maps
					Ends(R, T);
					if (!R.bBad) { S.Textures.Reset(); S.Textures.Append(Slot, 6); }
					continue;
				}
				// BSShaderProperty (nif.xml, bsver <= 34): NiShadeProperty flags, shader type, flags 1, flags 2, environment map scale; then per kind
				S.Shader = T; S.Textures.Reset();
				ObjectNET(R, T); R.Get<uint16>();
				S.FoShaderType = int32(R.Get<uint32>()); S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>(); S.EnvScale = R.Get<float>();
				const bool bLit = T == TEXT("BSShaderPPLightingProperty") || T == TEXT("Lighting30ShaderProperty") || T == TEXT("BSShaderNoLightingProperty") || T == TEXT("SkyShaderProperty") || T == TEXT("TileShaderProperty");   // BSShaderLightingProperty kinds: + texture clamp mode
				if (bLit) R.Get<uint32>();
				if (T == TEXT("BSShaderPPLightingProperty") || T == TEXT("Lighting30ShaderProperty"))
				{
					TextureSet(R.Get<int32>(), S);
					if (Bs > 14) { R.Get<float>(); R.Get<int32>(); }           // refraction strength, fire period
					if (Bs > 24) { S.ParallaxPasses = R.Get<float>(); S.ParallaxScale = R.Get<float>(); }
				}
				else if (T == TEXT("BSShaderNoLightingProperty"))
				{
					S.Textures.Add(R.Sized());
					if (Bs > 26) for (float& F : S.Falloff) F = R.Get<float>();
				}
				else if (T == TEXT("SkyShaderProperty")) { S.Textures.Add(R.Sized()); S.SkyType = int32(R.Get<uint32>()); }
				else if (T == TEXT("TileShaderProperty") || T == TEXT("TallGrassShaderProperty")) S.Textures.Add(R.Sized());
				Ends(R, T);
			}
		}
		// @fnv 0x00a7b940 (NiTriShapeData::LoadBinary: triangle list, match groups)
		// @fnv 0x00a8aa30 (NiTriBasedGeomData::LoadBinary: triangle count after the NiGeometryData fields)
		bool GeometryData(int32 Data, const FXf& X, FNifShape& S)    // NiTriShapeData / NiTriStripsData: points, normals, colours, UVs, triangles
		{
			const FString DT = Type(Data);
			FR D = Block(Data);                                                // NiGeometryData inherits NiObject: no name fields
			D.Get<int32>();                                                    // group id
			const uint32 Verts = D.Get<uint16>();
			D.Skip(2);                                                         // keep + compress flags
			if (D.Get<uint8>()) for (uint32 v = 0; v < Verts; ++v) S.Pos.Add(X.Point(D.V3()));
			const uint16 Flags = D.Get<uint16>();                              // BS data flags (BS202)
			if (Bs > 34) D.Get<uint32>();                                      // material CRC (Skyrim and later; not Fallout 3 / NV)
			if (D.Get<uint8>())
			{
				for (uint32 v = 0; v < Verts; ++v) S.Normal.Add(X.Dir(D.V3()).GetSafeNormal());
				if (Flags & 0x1000) D.Skip(int64(Verts) * 24);                // tangents + bitangents
			}
			D.Skip(16);                                                        // bounding sphere
			if (D.Get<uint8>()) for (uint32 v = 0; v < Verts; ++v) { const float C[4] = {D.Get<float>(), D.Get<float>(), D.Get<float>(), D.Get<float>()}; S.Color.Add(FLinearColor(C[0], C[1], C[2], C[3]).ToFColor(false)); }
			if (Flags & 1) for (uint32 v = 0; v < Verts; ++v) { const float U = D.Get<float>(); S.UV.Add({U, D.Get<float>()}); }
			D.Get<uint16>(); D.Get<int32>();                                   // consistency, additional data
			const uint32 Tris = D.Get<uint16>();
			if (DT == TEXT("NiTriShapeData"))
			{
				D.Get<uint32>();
				if (D.Get<uint8>()) for (uint32 t = 0; t < Tris * 3 && !D.bBad; ++t) S.Index.Add(D.Get<uint16>());
				if (Fo) { const uint32 MG = D.Get<uint16>(); for (uint32 g = 0; g < MG && !D.bBad; ++g) D.Skip(int64(D.Get<uint16>()) * 2); }   // shared-normal match groups
			}
			else if (DT == TEXT("NiTriStripsData"))
			{
				TArray<uint16> Len; const uint32 Strips = D.Get<uint16>();
				for (uint32 i = 0; i < Strips; ++i) Len.Add(D.Get<uint16>());
				if (D.Get<uint8>())
					for (uint16 L : Len)
					{
						TArray<uint16> Pt; for (uint16 i = 0; i < L; ++i) Pt.Add(D.Get<uint16>());
						StripTris(Pt, S.Index);
					}
			}
			else { Why = TEXT("data block ") + DT; return false; }
			if (Fo) Ends(D, DT);
			if (D.bBad) Why = FString::Printf(TEXT("%s ran past its end (verts %u, flags %04X, size %lld)"), *DT, Verts, Flags, D.N);
			return !D.bBad;
		}

// ---- Effects and moving nodes: notes, bool keys, the looping sequence, node animations, keys
		void Note(const FString& S) { Out.FxNotes.FindOrAdd(S)++; }
		float FloatMean(int32 Interp)    // NiFloatInterpolator: its pose value, or the mean of its NiFloatData keys
		{
			FR In = Block(Interp);
			const float Value = In.Get<float>();
			FR F = Block(In.Get<int32>());
			if (F.bBad) return Value < 1e30f ? Value : 0;
			const uint32 Keys = F.Get<uint32>(); const uint32 KT = Keys ? F.Get<uint32>() : 0; const int64 Step = KT == 2 ? 16 : KT == 3 ? 20 : 8;
			float Sum = 0;                                                     // UNPROVEN (registered at the end of this file): mean of the key values, not the timed curve
			for (uint32 k = 0; k < Keys && !F.bBad; ++k) { F.Get<float>(); Sum += F.Get<float>(); F.Skip(Step - 8); }
			if (Keys > 2) Note(TEXT("float keys: more than 2 (mean used)"));
			return Keys && !F.bBad ? Sum / Keys : 0;
		}
		bool BoolAny(int32 Interp, TArray<FVector2f>* Keys_ = nullptr)    // NiBool(Timeline)Interpolator: true if its value or any NiBoolData key is true; Keys_: (time, on) per key
		{
			FR In = Block(Interp);
			const uint8 Value = In.Get<uint8>();
			FR D = Block(In.Get<int32>());
			if (D.bBad) return Value == 1;
			const uint32 Keys = D.Get<uint32>(); const uint32 KT = Keys ? D.Get<uint32>() : 0; const int64 Step = KT == 2 ? 7 : KT == 3 ? 17 : 5;   // time + byte (quadratic: + 2 bytes, TBC: + 3 floats)
			bool bAny = false;
			for (uint32 k = 0; k < Keys && !D.bBad; ++k) { const float T = D.Get<float>(); const bool bOn = D.Get<uint8>() != 0; bAny |= bOn; if (Keys_) Keys_->Add({T, bOn ? 1.f : 0.f}); D.Skip(Step - 5); }
			return bAny;
		}
		struct FBlockOfSeq { int32 Ref, Ctrl; FString Node, Interp; };
		TArray<FBlockOfSeq> Loop; TSet<int32> InSeq; bool bLoopRead = false; float LoopStart = 0, LoopStop = 0, LoopFreq = 1;   // InSeq: controllers any sequence drives
		struct FPlayed { FString Name; TArray<FBlockOfSeq> Bl; uint32 Cycle = 2; float Fq = 1, T0 = 0, T1 = 0; };
		TArray<FPlayed> Played;                                                // every other sequence (Open, Close, Pull ...): played when the object is used or a script asks
		// The sequence a placed effect plays by itself: the first looping one (cycle 0) of the model's NiControllerManager.
		// UNPROVEN (registered at the end of this file): rule read off the files of the game MSTT effects (no scripts: Idle, AnimIdle01, mLoop all loop); no code that starts it was found.
		const TArray<FBlockOfSeq>& LoopBlocks()
		{
			if (bLoopRead) return Loop;
			bLoopRead = true;
			bool bLoopFound = false;
			const int32 Man = Out.BlockTypes.IndexOfByKey(TEXT("NiControllerManager"));
			FR M = Block(Man);
			M.Skip(26 + 1);                                                    // time controller base, cumulative
			const uint32 NS = M.Get<uint32>();
			for (uint32 q = 0; q < NS && !M.bBad; ++q)
			{
				FR S = Block(M.Get<int32>());
				const FString SqName = Name(S.Get<uint32>());
				TArray<FBlockOfSeq> Bl; const uint32 NB = S.Get<uint32>(); S.Get<uint32>();
				for (uint32 k = 0; k < NB && !S.bBad; ++k)                     // ControlledBlock (20.2.0.7): interp, controller, priority, 5 strings
				{
					FBlockOfSeq B; B.Ref = S.Get<int32>(); B.Ctrl = S.Get<int32>(); S.Get<uint8>();
					B.Node = Name(S.Get<uint32>()); S.Get<uint32>(); S.Get<uint32>(); S.Get<uint32>(); B.Interp = Name(S.Get<uint32>());
					Bl.Add(B); InSeq.Add(B.Ctrl);
				}
				S.Get<float>(); S.Get<int32>();
				const uint32 Cycle = S.Get<uint32>(); const float Fq = S.Get<float>(); const float T0 = S.Get<float>(), T1 = S.Get<float>();   // cycle, frequency, start, stop
				if (!S.bBad && Cycle == 0 && !bLoopFound) { Loop = MoveTemp(Bl); bLoopFound = true; LoopStart = T0; LoopStop = T1; LoopFreq = Fq; }   // CYCLE_LOOP
				else if (!S.bBad) Played.Add({SqName, MoveTemp(Bl), Cycle, Fq, T0, T1});
			}
			return Loop;
		}
		void Ends(const FR& R, const FString& T) { if (R.bBad || R.P != R.N) Note(FString::Printf(TEXT("%s size: read %lld of %lld"), *T, R.P, R.N)); }   // self-check: bytes read == block size
		FXf At(int32 Ref, const FXf& Else) { const FXf* X = NodeX.Find(Ref); if (!X && Ref >= 0) Note(TEXT("pointed-at object not in the walk")); return X ? *X : Else; }

		// A node that moves by itself: its own NiTransformController (playing alone, timing from the controller), or a
		// NiTransformInterpolator for its name in the looping sequence (timing from the sequence). Returns the new anim or -1.
		static FQuat4f TurnOf(const FXf& Own)    // the node's turn as a quaternion (UE matrices take row vectors: the transpose)
		{
			FMatrix44f Mu = FMatrix44f::Identity;
			for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Mu.M[k][r] = Own.M[r][k];
			FQuat4f Q(Mu); Q.Normalize(); return Q;
		}
		int32 MakeAnim(int32 I, const FString& NodeName, int32 Ctrl, const FXf& Rel, int32 ParentAnim, const FXf& Own, int32 Board = -1)
		{
			FNifAnim A; int32 Interp = -1;
			A.Billboard = Board;
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16 && Interp < 0; ++n)
			{
				const int32 Self = c;
				const FString CT = Type(c);
				FR K = Block(c);
				c = K.Get<int32>();
				if (CT != TEXT("NiTransformController")) continue;
				const uint16 Fl = K.Get<uint16>(); A.Freq = K.Get<float>(); A.Phase = K.Get<float>(); A.Start = K.Get<float>(); A.Stop = K.Get<float>(); K.Get<int32>();
				A.Cycle = (Fl >> 1) & 3;
				const int32 In = K.Get<int32>();
				if (Type(In) == TEXT("NiTransformInterpolator")) Interp = In;
				else if (Type(In) == TEXT("NiBlendTransformInterpolator"))         // the manager's sequences drive it
					for (const FBlockOfSeq& B : LoopBlocks())
						if (B.Ctrl == Self && Type(B.Ref) == TEXT("NiTransformInterpolator")) { Interp = B.Ref; A.Start = LoopStart; A.Stop = LoopStop; A.Freq = LoopFreq; A.Phase = 0; A.Cycle = 0; A.bSeq = true; }
			}
			if (Interp < 0 && !NodeName.IsEmpty())                             // shared controller on the root (NiMultiTargetTransformController): the looping sequence names the node
				for (const FBlockOfSeq& B : LoopBlocks())
					if (B.Node == NodeName && Type(B.Ref) == TEXT("NiTransformInterpolator")) { Interp = B.Ref; A.Start = LoopStart; A.Stop = LoopStop; A.Freq = LoopFreq; A.Phase = 0; A.Cycle = 0; A.bSeq = true; }
			if (Interp < 0 && Board >= 0)                                      // a still billboard: a mover with no keys (turned to the camera each frame)
			{
				A.RestT = Own.T; A.RestS = Own.S; A.RestQ = TurnOf(Own);
				A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
				return Out.Anims.Add(MoveTemp(A));
			}
			if (Interp < 0 && !NodeName.IsEmpty())                             // a node only played sequences move (doors' Open / Close): still at its own pose until one plays
			{
				LoopBlocks();
				TArray<TPair<int32, int32>> Its;                                   // (played sequence, its interpolator for this node)
				for (int32 q = 0; q < Played.Num(); ++q) for (const FBlockOfSeq& B : Played[q].Bl) if (B.Node == NodeName && Type(B.Ref) == TEXT("NiTransformInterpolator")) Its.Add({q, B.Ref});
				if (!Its.IsEmpty())
				{
					A.RestT = Own.T; A.RestS = Own.S; A.RestQ = TurnOf(Own); A.bSeq = true;
					A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
					const int32 Ai = Out.Anims.Add(A);
					for (const TPair<int32, int32>& It : Its)
					{
						const FPlayed& Q = Played[It.Key];
						FNif::FSeqTrack& Tr = Out.SeqTracks.AddDefaulted_GetRef();
						Tr.Seq = Q.Name; Tr.Anim = Ai; Tr.Keys = Out.Anims[Ai];
						Tr.Keys.Start = Q.T0; Tr.Keys.Stop = Q.T1; Tr.Keys.Freq = Q.Fq; Tr.Keys.Phase = 0; Tr.Keys.Cycle = Q.Cycle;
						ReadKeys(It.Value, Tr.Keys, Own);
					}
					return Ai;
				}
			}
			if (Interp < 0) return -1;
			ReadKeys(Interp, A, Own);
			if (A.QT.IsEmpty() && A.TK.IsEmpty() && A.SK.IsEmpty() && A.Eul[0].IsEmpty() && A.Eul[1].IsEmpty() && A.Eul[2].IsEmpty() && Board < 0) return -1;   // nothing moves
			A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
			return Out.Anims.Add(MoveTemp(A));
		}
		void ReadKeys(int32 Interp, FNifAnim& A, const FXf& Own)   // a NiTransformInterpolator: its pose (missing channels: the node's own) + its NiTransformData keys
		{
			FR R = Block(Interp);
			A.RestT = R.V3(); const float w = R.Get<float>(), x = R.Get<float>(), y = R.Get<float>(), z = R.Get<float>(); A.RestQ = FQuat4f(x, y, z, w); A.RestS = R.Get<float>();
			if (!(FMath::Abs(A.RestT.X) < 1e30f)) A.RestT = Own.T;                // a channel with no pose value (nif.xml INV_FLT): the node's own
			if (!(FMath::Abs(A.RestS) < 1e30f)) A.RestS = Own.S;
			const bool bPoseTurn = FMath::Abs(w) < 1e30f;
			if (!bPoseTurn)
			{
				A.RestQ = TurnOf(Own);
				float M[3][3], Df = 0; QuatRows(A.RestQ, M);                   // check: back to rows gives the node's turn
				for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Df = FMath::Max(Df, FMath::Abs(M[r][k] - Own.M[r][k]));
				Note(Df < 1e-3f ? TEXT("rest turn taken from the node: round trip ok") : TEXT("rest turn taken from the node: round trip WRONG"));
			}
			if (bPoseTurn)                                            // check the quaternion maths: rest pose turn vs the node's stored turn
			{
				float M[3][3]; QuatRows(A.RestQ, M);
				float Same = 0, Turned = 0;
				for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) { Same = FMath::Max(Same, FMath::Abs(M[r][k] - Own.M[r][k])); Turned = FMath::Max(Turned, FMath::Abs(M[k][r] - Own.M[r][k])); }
				if (Same < 1e-3f) ++Out.RestSame; else if (Turned < 1e-3f) ++Out.RestTurned;
			}
			FR D = Block(R.Get<int32>());
			if (!D.bBad)                                                       // NiTransformData (NiKeyframeData)
			{
				const uint32 NR = D.Get<uint32>();
				if (NR)
				{
					const uint32 RT = D.Get<uint32>();
					if (RT != 4) for (uint32 k = 0; k < NR && !D.bBad; ++k) { A.QT.Add(D.Get<float>()); const float qw = D.Get<float>(), qx = D.Get<float>(), qy = D.Get<float>(), qz = D.Get<float>(); A.QV.Add(FQuat4f(qx, qy, qz, qw)); if (RT == 3) D.Skip(12); }
					else for (int e = 0; e < 3; ++e) FloatKeys(D, A.Eul[e]);
				}
				const uint32 NT = D.Get<uint32>();
				if (NT)
				{
					const uint32 KT = D.Get<uint32>();
					for (uint32 k = 0; k < NT && !D.bBad; ++k) { const float t = D.Get<float>(); const FVector3f V = D.V3(); A.TK.Add(FVector4f(t, V.X, V.Y, V.Z)); D.Skip(KT == 2 ? 24 : KT == 3 ? 12 : 0); }
				}
				FloatKeys(D, A.SK);
				if (D.bBad || D.P != D.N) { Note(TEXT("NiTransformData size")); A.QT.Reset(); A.QV.Reset(); A.TK.Reset(); A.SK.Reset(); for (auto& E : A.Eul) E.Reset(); }
				if (A.Eul[0].Num() + A.Eul[1].Num() + A.Eul[2].Num() > 0)         // check the X/Y/Z order: first keys vs the node's stored turn
				{
					const float E[3] = {A.Eul[0].Num() ? A.Eul[0][0].Y : 0.f, A.Eul[1].Num() ? A.Eul[1][0].Y : 0.f, A.Eul[2].Num() ? A.Eul[2][0].Y : 0.f};
					const FQuat4f Qx(FVector3f(1, 0, 0), E[0]), Qy(FVector3f(0, 1, 0), E[1]), Qz(FVector3f(0, 0, 1), E[2]);
					const FQuat4f Orders[2] = {Qz * Qy * Qx, Qx * Qy * Qz};
					const TCHAR* Names_[2] = {TEXT("Rz Ry Rx"), TEXT("Rx Ry Rz")};
					bool bAny = false;
					for (int o = 0; o < 2; ++o)
					{
						float M[3][3]; QuatRows(FQuat4f(Orders[o].X, Orders[o].Y, Orders[o].Z, Orders[o].W), M);
						float Df = 0; for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Df = FMath::Max(Df, FMath::Abs(M[r][k] - Own.M[r][k]));
						if (Df < 1e-3f) { Note(FString(TEXT("X/Y/Z keys: first keys = node turn with ")) + Names_[o]); bAny = true; }
					}
					if (!bAny) Note(TEXT("X/Y/Z keys: first keys differ from the node turn (no check)"));
				}
			}
		}
		void FloatKeys(FR& D, TArray<FVector2f>& Out_)    // KeyGroup<float>
		{
			const uint32 N = D.Get<uint32>(); if (!N) return;
			const uint32 KT = D.Get<uint32>();
			for (uint32 k = 0; k < N && !D.bBad; ++k) { const float t = D.Get<float>(); Out_.Add({t, D.Get<float>()}); D.Skip(KT == 2 ? 8 : KT == 3 ? 12 : 0); }
		}

		FNifParticles::FSpawn Spawn(int32 Ref)    // NiPSysSpawnModifier (nif.xml): modifier head, generations, chance, min / max count, speed / direction variation, life, life variation
		{
			FNifParticles::FSpawn Sp;
			if (Type(Ref) != TEXT("NiPSysSpawnModifier")) { if (Ref >= 0) Note(TEXT("spawn modifier is ") + Type(Ref)); return Sp; }
			FR B = Block(Ref); B.Get<uint32>(); B.Get<uint32>(); B.Get<int32>(); const bool bActiveMod = B.Get<uint8>() != 0;   // name, order, target, active: an inactive modifier does nothing (nif.xml NiPSysModifier Active)
			Sp.Gens = B.Get<uint16>(); Sp.Chance = B.Get<float>(); Sp.MinN = B.Get<uint16>(); Sp.MaxN = B.Get<uint16>();
			Sp.SpeedVar = B.Get<float>(); Sp.DirVar = B.Get<float>(); Sp.Life = B.Get<float>(); Sp.LifeVar = B.Get<float>();
			Ends(B, TEXT("NiPSysSpawnModifier"));
			Sp.bOn = !B.bBad && bActiveMod;
			return Sp;
		}
// ---- Particles
		// NiParticleSystem + NiPSysData + modifiers + emitter controller (layouts: nif.xml, Skyrim LE/SE)
		void Particles(int32 I, const FXf& X)
		{
			FR R = Block(I);
			FNifParticles P;
			AVObject(R, Type(I), &P.Look.Name);
			const int32 Ctrl = LastCtrl;
			int32 Data = -1, Sh, Al;
			if (Bs >= 100) { R.Skip(16); R.Get<int32>(); Sh = R.Get<int32>(); Al = R.Get<int32>(); R.Get<uint64>(); R.Skip(8); Data = R.Get<int32>(); }   // bound, skin, shader, alpha, vertex desc, far/near, data
			else { Data = R.Get<int32>(); R.Get<int32>(); R.Skip(int64(R.Get<uint32>()) * 4); R.Get<int32>(); R.Get<uint8>(); Sh = R.Get<int32>(); Al = R.Get<int32>(); R.Skip(8); }
			P.bWorld = R.Get<uint8>() != 0;
			TArray<int32> Mods; const uint32 NM = R.Get<uint32>();
			for (uint32 m = 0; m < NM && !R.bBad; ++m) Mods.Add(R.Get<int32>());
			Ends(R, TEXT("NiParticleSystem"));
			Shader(Sh, P.Look); Alpha(Al, P.Look);
			if (const int32* NA = NodeAnim.Find(I)) P.Anim = *NA;
			P.At = X.T; P.AxisX = X.Dir({1, 0, 0}); P.AxisY = X.Dir({0, 1, 0}); P.AxisZ = X.Dir({0, 0, 1});

			FR D = Block(Data);                                                // NiPSysData (BS202: no per-particle arrays)
			D.Get<int32>(); P.Max = D.Get<uint16>(); D.Skip(3); D.Skip(2 + 4 + 1 + 16 + 1 + 2 + 4);   // group, max, keep/compress/has verts, flags, CRC, normals, bound, colours, consistency, additional
			D.Skip(1 + 2 + 5);                                                 // has radii, num active, has sizes / rotations / angles / axes / texture indices
			const uint32 NF = D.Get<uint32>();
			for (uint32 f = 0; f < NF && !D.bBad; ++f) P.Frames.Add(V4(D));
			D.Skip(4 + 2 + 12 + 1);                                            // aspect ratio, flags, speed-to-aspect x3, has rotation speeds
			if (Type(Data) == TEXT("BSStripPSysData")) { P.bStrip = true; P.StripPoints = D.Get<uint16>(); P.StripCap[0] = D.Get<float>(); P.StripCap[1] = D.Get<float>(); D.Get<uint8>(); }   // max points, start / end cap size, z prepass
			Ends(D, Type(Data));

			bool bEmitter = false;
			for (int32 M : Mods)
			{
				const FString T = Type(M);
				FR B = Block(M);
				B.Get<uint32>(); B.Get<uint32>(); B.Get<int32>();                  // name, order, target
				if (!B.Get<uint8>()) { Note(T + TEXT(" off")); continue; }
				if (T == TEXT("NiPSysBoxEmitter") || T == TEXT("NiPSysSphereEmitter") || T == TEXT("NiPSysCylinderEmitter") || T == TEXT("NiPSysMeshEmitter"))
				{
					if (bEmitter) { Note(TEXT("second emitter (not used)")); continue; }
					bEmitter = true; P.Emitter = T;
					P.Speed = B.Get<float>(); P.SpeedVar = B.Get<float>(); P.Decl = B.Get<float>(); P.DeclVar = B.Get<float>(); P.Planar = B.Get<float>(); P.PlanarVar = B.Get<float>();
					P.Color = B.C4();
					P.Radius = B.Get<float>(); P.RadiusVar = B.Get<float>(); P.Life = B.Get<float>(); P.LifeVar = B.Get<float>();
					if (T == TEXT("NiPSysMeshEmitter"))
					{
						TArray<int32> Meshes; const uint32 NMesh = B.Get<uint32>();
						for (uint32 m = 0; m < NMesh && !B.bBad; ++m) Meshes.Add(B.Get<int32>());
						P.VelType = B.Get<uint32>(); P.EmitFrom = B.Get<uint32>(); P.EmitAxis = B.V3();
						for (int32 Me : Meshes)                                    // the emitter meshes' points + triangles, model space (hidden helper shapes too)
						{
							const FString MT = Type(Me);
							FR Mr = Block(Me);
							FNifShape S;
							const FXf MX = At(Me, X);
							AVObject(Mr, MT, &S.Name);
							const bool bGeo = MT == TEXT("NiTriShape") || MT == TEXT("NiTriStrips") || MT == TEXT("BSLODTriShape");
							const bool bOk = bGeo ? Geometry(Mr, MX, S) : MT.StartsWith(TEXT("BS")) && MT.Contains(TEXT("TriShape")) && TriShape(Mr, MX, S, MT == TEXT("BSDynamicTriShape"));
							if (!bOk || S.Pos.IsEmpty()) { Note(TEXT("mesh emitter shape not read: ") + MT); continue; }
						if (S.bSkinned && !bGeo) for (FVector3f& Pt : S.Pos) Pt = MX.Point(Pt);   // UNPROVEN (registered): skinned emitter shapes placed by their node, not by bones
							const uint32 Base = P.EmitPos.Num();
							P.EmitPos.Append(S.Pos);
							for (int32 v = 0; v < S.Pos.Num(); ++v) P.EmitNormal.Add(S.Normal.IsValidIndex(v) ? S.Normal[v] : FVector3f::UpVector);
							for (uint32 Ix : S.Index) P.EmitTri.Add(Base + Ix);
						}
						if (P.EmitPos.IsEmpty()) Note(TEXT("mesh emitter with no points (sent from its system's centre)"));
					}
					else
					{
						const int32 Eo = B.Get<int32>();
						const FXf E = At(Eo, X);
						if (const int32* EA = NodeAnim.Find(Eo)) P.Anim = *EA;
						P.At = E.T; P.AxisX = E.Dir({1, 0, 0}); P.AxisY = E.Dir({0, 1, 0}); P.AxisZ = E.Dir({0, 0, 1});
						if (T == TEXT("NiPSysBoxEmitter")) P.Box = B.V3() * E.S;
						else if (T == TEXT("NiPSysSphereEmitter")) P.Box.X = B.Get<float>() * E.S;
						else { P.Box.X = B.Get<float>() * E.S; P.Box.Z = B.Get<float>() * E.S; }
					}
				}
				else if (T == TEXT("NiPSysGravityModifier"))
				{
					const FXf G = At(B.Get<int32>(), X);
					const FVector3f Axis = B.V3(); P.Decay = B.Get<float>(); const float Strength = B.Get<float>(); const uint32 Force = B.Get<uint32>(); P.GravityAt = G.T;
					P.Turbulence = B.Get<float>(); B.Get<float>(); const bool bAligned = B.Get<uint8>() != 0;
					if (Force == 1) P.SphereGravity += Strength;                // FORCE_SPHERICAL: toward the gravity object
					else P.Gravity += (bAligned ? Axis : G.Dir(Axis)).GetSafeNormal() * Strength;
				}
				else if (T == TEXT("NiPSysAgeDeathModifier")) { const bool bOn = B.Get<uint8>() != 0; const int32 Sp = B.Get<int32>(); if (bOn) P.DeathSpawn = Spawn(Sp); }
				else if (T == TEXT("NiPSysSpawnModifier")) { Spawn(M); B.P = B.N; }             // in the list it spawns nothing by itself (age-death / colliders use it): read for its size check
				else if (T == TEXT("NiPSysPositionModifier")) {}                   // no fields: particles move by their speed (the sim does)
				else if (T == TEXT("NiPSysBoundUpdateModifier")) B.Get<uint16>();   // update skip: bounds only (UE bounds its own)
				else if (T == TEXT("BSPSysLODModifier")) for (float& F : P.Lod) F = B.Get<float>();
				else if (T == TEXT("BSPSysStripUpdateModifier")) P.StripDelta = B.Get<float>();
				else if (T == TEXT("NiPSysBombModifier"))
				{
					FNifParticles::FBomb& Bm = P.Bombs.AddDefaulted_GetRef();
					const FXf O = At(B.Get<int32>(), X); const FVector3f Ax = B.V3();
					Bm.At = O.T; Bm.Axis = O.Dir(Ax).GetSafeNormal(); Bm.Decay = B.Get<float>(); Bm.DeltaV = B.Get<float>(); Bm.DecayType = B.Get<uint32>(); Bm.Symmetry = B.Get<uint32>();
				}
				else if (T == TEXT("BSPSysInheritVelocityModifier")) { B.Get<int32>(); P.InheritChance = B.Get<float>(); P.InheritMult = B.Get<float>(); P.InheritVar = B.Get<float>(); }   // inherit object: the emitter's own node (UNPROVEN, registered: its spot is taken)
				else if (T == TEXT("NiPSysColliderManager"))
				{
					for (int32 Cr = B.Get<int32>(), n = 0; Cr >= 0 && n < 16; ++n)       // the collider chain (Next Collider)
					{
						const FString CT = Type(Cr);
						FR K = Block(Cr);
						FNifParticles::FCollider Co;
						Co.Bounce = K.Get<float>(); const bool bSpawn = K.Get<uint8>() != 0; Co.bDie = K.Get<uint8>() != 0; const int32 Sp = K.Get<int32>(); K.Get<int32>();
						const int32 Next = K.Get<int32>(); const FXf O = At(K.Get<int32>(), X);
						if (bSpawn) Co.Spawn = Spawn(Sp);
						Co.At = O.T;
						if (CT == TEXT("NiPSysPlanarCollider"))
						{
							const float W = K.Get<float>(), H = K.Get<float>(); const FVector3f Xa = K.V3(), Ya = K.V3();
							Co.AxisX = O.Dir(Xa).GetSafeNormal(); Co.AxisY = O.Dir(Ya).GetSafeNormal(); Co.Half = FVector2f(W, H) * 0.5f * O.S;   // UNPROVEN (registered): Width / Height read as full sizes
						}
						else if (CT == TEXT("NiPSysSphericalCollider")) { Co.bPlane = false; Co.Radius = K.Get<float>() * O.S; }
						else { Note(TEXT("collider not read: ") + CT); break; }
						Ends(K, CT);
						P.Colliders.Add(Co);
						Cr = Next;
					}
				}
				else if (T == TEXT("NiPSysDragModifier")) { B.Get<int32>(); B.V3(); P.Drag = B.Get<float>(); B.Skip(8); }
				else if (T == TEXT("NiPSysRotationModifier"))
				{
					P.Spin = B.Get<float>(); P.SpinVar = B.Get<float>(); P.Angle = B.Get<float>(); P.AngleVar = B.Get<float>();
					P.bRandomSpinSign = B.Get<uint8>() != 0; B.Get<uint8>(); B.V3();   // random axis + axis: quads turn round the view direction only
				}
				else if (T == TEXT("BSPSysSimpleColorModifier"))
				{
					for (float& F : P.Fade) F = B.Get<float>();
					for (FLinearColor& C : P.Colors) C = B.C4();
					P.bColors = true;
				}
				else if (T == TEXT("BSPSysScaleModifier")) { const uint32 N = B.Get<uint32>(); for (uint32 k = 0; k < N && !B.bBad; ++k) P.Scales.Add(B.Get<float>()); }
				else if (T == TEXT("BSPSysSubTexModifier")) { for (float& F : P.SubTex) F = B.Get<float>(); P.bSubTex = true; }
				else { Note(T + TEXT(" (not used)")); continue; }
				Ends(B, T);
			}
			if (!bEmitter) { Note(TEXT("no emitter: system skipped")); return; }

			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)                 // emitter controller: birth rate from its float interpolator
			{
				const int32 Me = c;
				const FString CT = Type(c);
				FR K = Block(c);
				c = K.Get<int32>();
				const bool bMulti = CT == TEXT("BSPSysMultiTargetEmitterCtlr");      // master particle systems (MPS files): + max emitters, master ptr
				if (CT != TEXT("NiPSysEmitterCtlr") && !bMulti) continue;
				K.Skip(2 + 16 + 4);                                            // flags, frequency, phase, start, stop, target
				int32 Interp = K.Get<int32>(); K.Get<uint32>(); K.Get<int32>();
				if (bMulti) { K.Get<uint16>(); K.Get<int32>(); }
				Ends(K, CT);
				LoopBlocks();
				if (InSeq.Contains(Me))                                        // driven by the model's sequences: only what the looping one says
				{
					P.bSeq = true;
					bool bLoop = false, bActive = true;
					for (const FBlockOfSeq& B : Loop)
						if (B.Ctrl == Me)
						{
							bLoop = true;
							if (B.Interp == TEXT("BirthRate")) Interp = B.Ref;
							if (B.Interp == TEXT("EmitterActive")) { P.OnKeys.Reset(); bActive = BoolAny(B.Ref, &P.OnKeys); P.LoopStart = LoopStart; P.LoopStop = LoopStop; }
						}
					if (!bLoop || !bActive) { Note(TEXT("emitter off in the looping sequence (on when a script plays another)")); continue; }
				}
				if (Type(Interp) != TEXT("NiFloatInterpolator")) { Note(TEXT("birth rate interpolator ") + Type(Interp)); continue; }
				P.BirthRate = FloatMean(Interp);
			}
			if (P.BirthRate <= 0) Note(TEXT("no birth rate"));
			Out.Particles.Add(MoveTemp(P));
		}

// ---- Bones and the node walk
		// FNif::Bones: every node kind with children (NiNode, BSFadeNode, NiBillboardNode ...), its LOCAL transform; hidden flags ignored (a skeleton's bones are not drawn parts).
		static FQuat4f QuatOfRows(const float M[3][3])   // inverse of QuatRows (M = rotation used as M * column vector)
		{
			const float Tr = M[0][0] + M[1][1] + M[2][2];
			float W, X, Y, Z;
			if (Tr > 0) { const float S = FMath::Sqrt(Tr + 1.f) * 2; W = 0.25f * S; X = (M[2][1] - M[1][2]) / S; Y = (M[0][2] - M[2][0]) / S; Z = (M[1][0] - M[0][1]) / S; }
			else if (M[0][0] > M[1][1] && M[0][0] > M[2][2]) { const float S = FMath::Sqrt(1.f + M[0][0] - M[1][1] - M[2][2]) * 2; W = (M[2][1] - M[1][2]) / S; X = 0.25f * S; Y = (M[0][1] + M[1][0]) / S; Z = (M[0][2] + M[2][0]) / S; }
			else if (M[1][1] > M[2][2]) { const float S = FMath::Sqrt(1.f + M[1][1] - M[0][0] - M[2][2]) * 2; W = (M[0][2] - M[2][0]) / S; X = (M[0][1] + M[1][0]) / S; Y = 0.25f * S; Z = (M[1][2] + M[2][1]) / S; }
			else { const float S = FMath::Sqrt(1.f + M[2][2] - M[0][0] - M[1][1]) * 2; W = (M[1][0] - M[0][1]) / S; X = (M[0][2] + M[2][0]) / S; Y = (M[1][2] + M[2][1]) / S; Z = 0.25f * S; }
			FQuat4f Q(X, Y, Z, W); Q.Normalize(); return Q;
		}
		void BoneWalk(int32 I, int32 ParentBone, int32 Depth)
		{
			if (Depth > 64 || I < 0) return;
			const FString T = Type(I);
			if (!T.EndsWith(TEXT("Node"))) return;
			FR R = Block(I);
			FString Name;
			const FXf X = AVObject(R, T, &Name);
			const uint32 C = R.Get<uint32>();
			TArray<int32> Kids;
			for (uint32 c = 0; c < C && !R.bBad; ++c) Kids.Add(R.Get<int32>());
			if (R.bBad) return;
			FNif::FBone& B = Out.Bones.AddDefaulted_GetRef();
			B.Name = Name; B.Parent = ParentBone; B.T = X.T; B.S = X.S; B.Q = QuatOfRows(X.M);
			const int32 Me = Out.Bones.Num() - 1;
			for (int32 K : Kids) BoneWalk(K, Me, Depth + 1);
		}

		// Parent: model space (collision); Rel: relative to the nearest moving node Anim (drawing). Depth 0 = a root: its own transform is dropped
		bool Node(int32 I, const FXf& Parent, const FXf& Rel, int32 Anim, int32 Depth, FString& Error)
		{
			if (Depth > 64) { Error = TEXT("node tree too deep"); return false; }
			const FString T = Type(I);
			FR R = Block(I);
			if (R.bBad) { Error = FString::Printf(TEXT("bad block %d"), I); return false; }
			FNifShape S;
			S.Type = T;
			// the game's texture-swap walk numbers every NiGeometry (shapes, strips, particle systems) in child order: TESModelTextureSwap::ApplyTextureSwapToNode 0x0048b130
			const bool bGeom = T.EndsWith(TEXT("TriShape")) || T.EndsWith(TEXT("TriStrips")) || T.EndsWith(TEXT("ParticleSystem")) || T == TEXT("NiLines");
			S.GeomIndex = bGeom ? GeomCount++ : -1;
			const FXf Own = AVObject(R, T, &S.Name);
			const TArray<int32> Extras = LastExtras; const int32 OwnCtrl = LastCtrl;
			struct FPropMark { TArray<int32>& A; int32 N; ~FPropMark() { A.SetNum(N); } } PropMark{PropStack, PropStack.Num()};   // this node's properties apply to it and everything under it
			PropStack.Append(LastProps);
			int32 Board = -1;                                                  // NiBillboardNode: after children + effects, its Billboard Mode (ushort, nif.xml)
			if (T == TEXT("NiBillboardNode")) { FR K = R; K.Skip(int64(K.Get<uint32>()) * 4); K.Skip(int64(K.Get<uint32>()) * 4); Board = K.Get<uint16>(); if (K.bBad || K.P != K.N) { Note(TEXT("NiBillboardNode size")); Board = -1; } }
			const FXf XM = Depth == 0 ? Parent : Parent.Then(Own);   // the game ignores the root's transform (v4 verify_placement seam test, 38 models)
			const int32 Moving = Depth > 0 ? MakeAnim(I, S.Name, OwnCtrl, Rel, Anim, Own, Board) : -1;
			for (int32 Ex : Extras) Extra(Ex, XM);
			const int32 A = Moving >= 0 ? Moving : Anim;
			const FXf X = Moving >= 0 ? FXf() : Depth == 0 ? Rel : Rel.Then(Own); S.At = ToXf(X); S.Own = ToXf(Own);
			NodeX.Add(I, X); NodeAnim.Add(I, A);
			if (!S.Name.IsEmpty()) Out.NodeAt.Add(S.Name, ToXf(XM));
			Collision(LastCollision, XM, S.Name);                                     // collision belongs to physics: kept even under a hidden part
			if ((LastFlags & 0x1) && Out.bKeepHidden) Out.CulledNames.Add(S.Name);                                // kept: the caller may un-hide it (SetAppCulled)
			else if (LastFlags & 0x1) { ++Out.Hidden; if (!bGeom) Out.bGeomUnsure = true; return true; }         // hidden in the game: not drawn, children too (their geometry is then not numbered here: bGeomUnsure)
			if (Depth > 0 && S.Name.Equals(TEXT("Bounding Box"), ESearchCase::IgnoreCase)) { ++Out.Hidden; return true; }
			if (bMarkers && (S.Name.StartsWith(TEXT("EditorMarker")) || S.Name.StartsWith(TEXT("VisibilityEditorMarker")))) { ++Out.Hidden; if (!bGeom) Out.bGeomUnsure = true; return true; }
			if (T == TEXT("BSTriShape") || T == TEXT("BSSubIndexTriShape") || T == TEXT("BSDynamicTriShape") || T == TEXT("BSMeshLODTriShape"))
			{
				if (!TriShape(R, X, S, T == TEXT("BSDynamicTriShape"))) { Error = FString::Printf(TEXT("%s %d: %s"), *T, I, *Why); return false; }
				S.Anim = A; S.Up = Up;
				if (S.bSkinned) Skinned.Add({Out.Shapes.Num(), LastSkin, X});
				Out.Shapes.Add(MoveTemp(S));
				return true;
			}
			if (Fo && (T.EndsWith(TEXT("TriShape")) || T.EndsWith(TEXT("TriStrips"))))   // NiTriShape, NiTriStrips, BSSegmentedTriShape (segment table after the NiGeometry fields: not read)
			{
				if (!FoGeometry(R, X, S)) { Error = FString::Printf(TEXT("%s %d: %s"), *T, I, *Why); return false; }
				if (T == TEXT("NiTriShape") || T == TEXT("NiTriStrips")) Ends(R, T);
				// port: 0x00b54b60 BSShaderManager_CreateTangentSpaceSimple part: the shape's NiBinaryExtraData "Tangent space (binormal & tangent vectors)" (exe 0x010ad7a8):
				//   N x 12 bytes = "second", then N x 12 = "first"; 0x00b69be0 BuildShaderGeometry puts them after the normals as [N | second | first], the same order the
				//   function's own fallback writes [N | binormals | tangents]: so the first block is the binormals, the second the tangents. Left out: the fallback (UV-built, MakeSkin keeps its own).
				for (int32 Ex : Extras)
				{
					if (Type(Ex) != TEXT("NiBinaryExtraData")) continue;
					FR E = Block(Ex); const uint32 Nm = E.Get<uint32>();
					if (Name(Nm) != TEXT("Tangent space (binormal & tangent vectors)")) continue;
					const uint32 Len = E.Get<uint32>(); const int32 Nv = S.Pos.Num();
					if (E.bBad || Len != uint32(Nv) * 24) { Note(TEXT("tangent space size")); break; }
					for (int32 v = 0; v < Nv; ++v) S.Binormal.Add(X.Dir(E.V3()));
					for (int32 v = 0; v < Nv; ++v) S.Tangent.Add(X.Dir(E.V3()));
					if (E.bBad) { S.Binormal.Reset(); S.Tangent.Reset(); }
					break;
				}
				S.Anim = A; S.Up = Up;
				if (S.bSkinned) Skinned.Add({Out.Shapes.Num(), LastSkin, X});
				Out.Shapes.Add(MoveTemp(S));
				return true;
			}
			if (T == TEXT("NiTriShape") || T == TEXT("NiTriStrips") || T == TEXT("BSLODTriShape"))
			{
				if (!Geometry(R, X, S)) { Error = FString::Printf(TEXT("%s %d: %s"), *T, I, *Why); return false; }
				S.Anim = A;
				Out.Shapes.Add(MoveTemp(S));
				return true;
			}
			if (!Fo && (T == TEXT("NiParticleSystem") || T == TEXT("BSStripParticleSystem"))) { PSys.Add({I, X}); return true; }   // Fallout 3 / NV particle systems: not decoded (counted as skipped)   // its anim: NodeAnim[I]
			if (T == TEXT("NiPointLight") || T == TEXT("NiAmbientLight"))       // port: 0x00a68ea0 + 0x00a72080 + 0x00a7d840 full (FNif::FLight)
			{
				FNif::FLight L; L.Name = Up.Num() ? Up.Last() : S.Name; L.bPoint = T == TEXT("NiPointLight"); L.At = XM.T;
				L.bOn = R.Get<uint8>() != 0; R.Skip(int64(R.Get<uint32>()) * 4);
				L.Dimmer = R.Get<float>();
				for (FLinearColor* C : { &L.Ambient, &L.Diffuse, &L.Specular }) { C->R = R.Get<float>(); C->G = R.Get<float>(); C->B = R.Get<float>(); C->A = 1; }
				if (L.bPoint) { L.Atten.X = R.Get<float>(); L.Atten.Y = R.Get<float>(); L.Atten.Z = R.Get<float>(); }
				if (R.bBad || R.P != R.N) Note(T + TEXT(" size")); else Out.Lights.Add(L);
				return true;
			}
			if (!T.EndsWith(TEXT("Node")) && T != TEXT("BSMasterParticleSystem")) { if (T.Contains(TEXT("Particle"))) Out.FxNotes.FindOrAdd(T)++; if (Fo && I < Seen.Num()) Seen[I] = false; return true; }   // not drawn (lights, markers...); Fallout 3 / NV: counted as skipped
			if (T != TEXT("NiNode") && T != TEXT("BSFadeNode") && T != TEXT("BSValueNode") && T != TEXT("NiSwitchNode") && T != TEXT("NiBillboardNode")) Out.NotRead.FindOrAdd(T + TEXT(" (own fields)"))++;
			const uint32 C = R.Get<uint32>();
			TArray<int32> Kids;
			for (uint32 c = 0; c < C && !R.bBad; ++c) Kids.Add(R.Get<int32>());
			if (R.bBad) { Error = FString::Printf(TEXT("%s %d"), *T, I); return false; }
			if (Fo && (T == TEXT("NiNode") || T == TEXT("BSFadeNode"))) { FR K = R; K.Skip(int64(K.Get<uint32>()) * 4); Ends(K, T); }   // effects list, then nothing: size self-check
			if (Fo && T == TEXT("NiLODNode")) { if (Kids.Num() > 1) Kids.SetNum(1); Note(TEXT("LOD node: only its first (nearest) child drawn")); }   // NiSwitchNode fields + LOD levels: the first child is the full-detail one
			if (T == TEXT("NiSwitchNode"))                                     // nif.xml: + effects, Switch Node Flags (ushort), Index (uint): only the active child is drawn
			{
				FR K = R; K.Skip(int64(K.Get<uint32>()) * 4); K.Get<uint16>(); const uint32 On = K.Get<uint32>();
				if (K.bBad || K.P != K.N) Note(TEXT("NiSwitchNode size"));
				else { Kids = Kids.IsValidIndex(On) ? TArray<int32>{Kids[On]} : TArray<int32>(); Note(TEXT("switch node: only its active child drawn")); }
			}
			if (T == TEXT("BSValueNode"))                                      // addon node: the game hangs the ADDN record with this number here (fire, smoke...)
			{
				R.Skip(int64(R.Get<uint32>()) * 4);                            // effects
				FNifAddon Ad; Ad.Index = R.Get<uint32>(); R.Get<uint8>();
				Ad.Anim = A; Ad.At = X.T; Ad.AxisX = X.Dir({X.S, 0, 0}); Ad.AxisY = X.Dir({0, X.S, 0}); Ad.AxisZ = X.Dir({0, 0, X.S});
				if (R.bBad || R.P != R.N) Out.FxNotes.FindOrAdd(TEXT("BSValueNode size"))++; else Out.Addons.Add(Ad);
			}
			Up.Add(S.Name);                                                         // the node names above each part (FNifShape::Up)
			for (int32 K : Kids) if (K >= 0 && !Node(K, XM, X, A, Depth + 1, Error)) { Up.Pop(); return false; }
			Up.Pop();
			return true;
		}
	};
}

// ---- FNif public side: Parse, loop time, sequence length
bool FNif::Parse(const TArray<uint8>& Bytes, FString& Error)
{
	FR R{Bytes.GetData(), Bytes.Num()};
	int64 E = 0; while (E < 64 && E < R.N && R.D[E] != '\n') ++E;
	if (!FString::ConstructFromPtrSize((const ANSICHAR*)R.D, E).StartsWith(TEXT("Gamebryo File Format"))) { Error = TEXT("not a nif"); return false; }
	R.P = E + 1;
	const uint32 Version = R.Get<uint32>(); R.Get<uint8>();
	const uint32 User = R.Get<uint32>(), Blocks = R.Get<uint32>();
	if (Version != 0x14020007 || User < 3) { Error = FString::Printf(TEXT("version %08X user %u"), Version, User); return false; }
	BsVersion = R.Get<uint32>();
	R.Str(R.Get<uint8>());                                                    // author
	if (BsVersion < 131) R.Str(R.Get<uint8>());                               // process script
	R.Str(R.Get<uint8>());                                                    // export script
	if (BsVersion >= 103) R.Str(R.Get<uint8>());                              // max filepath
	if (BsVersion != 83 && BsVersion != 100 && !IsFallout()) { Error = FString::Printf(TEXT("bs version %u"), BsVersion); return false; }
	TArray<FString> Types;
	const uint32 NT = R.Get<uint16>();
	for (uint32 i = 0; i < NT && !R.bBad; ++i) Types.Add(R.Sized());
	FParser Pr{*this, Bytes};
	Pr.Bs = BsVersion; Pr.Fo = IsFallout();
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) { const uint16 Ti = R.Get<uint16>() & 0x7FFF; BlockTypes.Add(Ti < Types.Num() ? Types[Ti] : FString()); }
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) Pr.Size.Add(R.Get<uint32>());
	const uint32 NS = R.Get<uint32>(); R.Get<uint32>();
	for (uint32 i = 0; i < NS && !R.bBad; ++i) Pr.Strings.Add(R.Sized());
	R.Skip(int64(R.Get<uint32>()) * 4);                                       // groups
	if (R.bBad) { Error = TEXT("header cut short"); return false; }
	int64 P = R.P;
	for (uint32 i = 0; i < Blocks; ++i) { Pr.Start.Add(P); P += Pr.Size[i]; }
	Pr.Seen.Init(false, Blocks);
	if (P > R.N) { Error = TEXT("blocks run past the end"); return false; }
	R.P = P;                                                                  // footer: Num Roots + root refs (nif.xml Footer)
	const uint32 Roots = R.Get<uint32>();
	for (uint32 i = 0; i < Roots && !R.bBad; ++i)
	{
		const int32 Root = R.Get<int32>();
		FR RB = Pr.Block(Root);                                               // root extra data: editor-marker switch
		RB.Get<uint32>();                                                     // name
		const uint32 NE = RB.Get<uint32>();
		for (uint32 e = 0; e < NE && !RB.bBad; ++e)
		{
			const int32 Ref = RB.Get<int32>();
			const bool bWasSeen = Ref >= 0 && Ref < Pr.Seen.Num() && Pr.Seen[Ref];
			FR X = Pr.Block(Ref);
			if (!bWasSeen && Ref >= 0 && Ref < Pr.Seen.Num() && Pr.Type(Ref) != TEXT("BSXFlags") && Pr.Type(Ref) != TEXT("NiStringExtraData") && Pr.Type(Ref) != TEXT("BSBound")) Pr.Seen[Ref] = false;   // only looked at for its name: still a gap
			if (Pr.Type(Ref) == TEXT("BSBound") && !Bound.bValid)                // nif.xml BSBound: name, Center (Vector3), Dimensions (Vector3): the half extents
			{
				FR Bb = Pr.Block(Ref); Bb.Get<uint32>(); const FVector3f Ce = Bb.V3();
				const FVector3f Dm = Bb.V3();
				if (!Bb.bBad) { Bound.bValid = true; Bound.Centre = Ce; Bound.Half = Dm; }
			}
			const uint32 Nm = X.Get<uint32>();                                // NiExtraData name
			const uint32 V = X.Get<uint32>();                                 // BSXFlags integer / NiStringExtraData string index
			if ((Pr.Type(Ref) == TEXT("BSXFlags") && (V & 0x20)) || (Pr.Type(Ref) == TEXT("NiStringExtraData") && Pr.Name(V) == TEXT("MRK"))) Pr.bMarkers = true;
			if (Pr.Type(Ref) == TEXT("NiStringExtraData") && Pr.Name(Nm) == TEXT("Prn")) Pr.Out.Prn = Pr.Name(V);   // weapons, armour: the body node it hangs on
		}
		if (Root >= 0 && !Pr.Node(Root, FXf(), FXf(), -1, 0, Error)) return false;
		if (bBones && Root >= 0) Pr.BoneWalk(Root, -1, 0);
	}
	for (const TPair<int32, FXf>& Sys : Pr.PSys) Pr.Particles(Sys.Key, Sys.Value);
	for (const FParser::FSkinned& K : Pr.Skinned) { Pr.Dismember(K); Pr.Skinning(K); }
	Pr.Joints();
	for (int32 i = 0; i < BlockTypes.Num(); ++i)                              // every sequence's name, timing and text keys (nif.xml NiSequence + NiControllerSequence, 20.2.0.7): kept for sequence play
	{
		if (BlockTypes[i] != TEXT("NiControllerSequence")) continue;
		FR S = Pr.Block(i);
		FSequence& Q = Sequences.AddDefaulted_GetRef();
		Q.Name = Pr.Name(S.Get<uint32>());
		const uint32 NB = S.Get<uint32>(); S.Get<uint32>(); S.Skip(int64(NB) * 29);   // controlled blocks: interp, controller, priority, 5 strings
		S.Get<float>(); const int32 Keys = S.Get<int32>(); Q.Cycle = S.Get<uint32>(); Q.Freq = S.Get<float>(); Q.Start = S.Get<float>(); Q.Stop = S.Get<float>();
		Q.Keys = Pr.TextKeys(Keys);
	}
	for (int32 i = 0; i < BlockTypes.Num(); ++i) if (!Pr.Seen[i] && BlockTypes[i] == TEXT("NiTextKeyExtraData")) NodeKeys.Append(Pr.TextKeys(i));   // on a node the walk did not reach (hidden)
	for (int32 i = 0; i < BlockTypes.Num(); ++i) if (!Pr.Seen[i]) NotRead.FindOrAdd(BlockTypes[i])++;
	for (int32 i = 0; bDescribe && i < BlockTypes.Num(); ++i)
	{
		const FString& T = BlockTypes[i];
		FR B = Pr.Block(i);
		FString Line = FString::Printf(TEXT("%d %s"), i, *T);
		if (T.EndsWith(TEXT("Node")) || T.Contains(TEXT("Shape")) || T.Contains(TEXT("ParticleSystem")))
		{
			FString Nm; const int32 Ctrl = Pr.ObjectNET(B, T, &Nm); const uint32 Fl = B.Get<uint32>();
			Line += FString::Printf(TEXT(" '%s' flags %X ctrl %d"), *Nm, Fl, Ctrl);
			if (T.EndsWith(TEXT("Node"))) { B.Skip(12 + 36 + 4 + 4); const uint32 C = B.Get<uint32>(); Line += TEXT(" kids"); for (uint32 c = 0; c < C && !B.bBad; ++c) Line += FString::Printf(TEXT(" %d"), B.Get<int32>()); }
		}
		else if (T == TEXT("NiControllerSequence"))                           // nif.xml NiSequence + ControlledBlock (20.2.0.7)
		{
			Line += FString::Printf(TEXT(" '%s'"), *Pr.Name(B.Get<uint32>()));
			const uint32 N = B.Get<uint32>(); B.Get<uint32>();
			for (uint32 k = 0; k < N && !B.bBad; ++k)
			{
				const int32 In = B.Get<int32>(), Ct = B.Get<int32>(); const uint8 Pri = B.Get<uint8>();
				const FString Node = Pr.Name(B.Get<uint32>()), Prop = Pr.Name(B.Get<uint32>()), CType = Pr.Name(B.Get<uint32>()), CId = Pr.Name(B.Get<uint32>()), IId = Pr.Name(B.Get<uint32>());
				Line += FString::Printf(TEXT(" | %s %s %s %s %s interp %d(%s) ctrl %d pri %u"), *Node, *Prop, *CType, *CId, *IId, In, *Pr.Type(In), Ct, Pri);
			}
			const float W = B.Get<float>(); B.Get<int32>(); const uint32 Cycle = B.Get<uint32>(); const float Fq = B.Get<float>(), T0 = B.Get<float>(), T1 = B.Get<float>();
			Line += FString::Printf(TEXT(" || weight %.2f cycle %u freq %.2f time %.2f..%.2f"), W, Cycle, Fq, T0, T1);
		}
		else if (T.EndsWith(TEXT("Controller")) || T.EndsWith(TEXT("Ctlr")) || T == TEXT("NiControllerManager"))
		{
			const int32 Next = B.Get<int32>(); const uint16 Fl = B.Get<uint16>(); const float Fq = B.Get<float>(), Ph = B.Get<float>(), T0 = B.Get<float>(), T1 = B.Get<float>(); const int32 Tg = B.Get<int32>();
			Line += FString::Printf(TEXT(" next %d flags %X freq %.2f phase %.2f time %.2f..%.2f target %d"), Next, Fl, Fq, Ph, T0, T1, Tg);
			if (T != TEXT("NiControllerManager")) Line += FString::Printf(TEXT(" interp %d"), B.Get<int32>());
		}
		Tree.Add(Line);
	}
	if (R.bBad) { Error = TEXT("footer cut short"); return false; }
	return true;
}

float NifLoopTime(float Seconds, float Freq, float Phase, float Start, float Stop, uint32 Cycle)
{
	float t = Seconds * Freq + Phase;
	const float Span = Stop - Start;
	if (Span > 1e-4f && Span < 1e30f)
	{
		if (Cycle == 2) t = FMath::Min(t, Span);                                 // once, then hold
		else if (Cycle == 1) { t = FMath::Fmod(FMath::Abs(t), 2 * Span); if (t > Span) t = 2 * Span - t; }   // back and forth
		else { t = FMath::Fmod(t, Span); if (t < 0) t += Span; }
		return t + Start;
	}
	return Start < 1e30f ? Start : 0;
}

FVector3f FNifTrack::At(float Seconds) const
{
	if (Keys.IsEmpty()) return FVector3f::ZeroVector;
	const float t = NifLoopTime(Seconds, Freq, Phase, Start, Stop, Cycle);
	if (Keys.Num() == 1 || t <= Keys[0].X) return FVector3f(Keys[0].Y, Keys[0].Z, Keys[0].W);
	for (int32 k = 1; k < Keys.Num(); ++k)
		if (t < Keys[k].X)
		{
			const FVector4f& P = Keys[k - 1]; const FVector4f& N = Keys[k];
			const float F = N.X > P.X ? (t - P.X) / (N.X - P.X) : 0;
			return FMath::Lerp(FVector3f(P.Y, P.Z, P.W), FVector3f(N.Y, N.Z, N.W), F);
		}
	return FVector3f(Keys.Last().Y, Keys.Last().Z, Keys.Last().W);
}

FNifXf FNif::AnimAt(int32 Ai, float Seconds) const { return AnimAt(Ai, Seconds, FString()); }

float FNif::SeqLength(const FString& Seq) const
{
	for (const FSeqTrack& T : SeqTracks) if (T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) return (T.Keys.Stop - T.Keys.Start) / FMath::Max(T.Keys.Freq, 1e-3f);
	return 0;
}

FNifXf FNif::AnimAt(int32 Ai, float Seconds, const FString& Seq) const
{
	if (!Anims.IsValidIndex(Ai)) return FNifXf();
	const FNifAnim* Own = &Anims[Ai];
	if (!Seq.IsEmpty()) for (const FSeqTrack& T : SeqTracks) if (T.Anim == Ai && T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) { Own = &T.Keys; break; }
	const FNifAnim& A = *Own;
	const float t = NifLoopTime(Seconds, A.Freq, A.Phase, A.Start, A.Stop, A.Cycle);
	auto Seg = [t](const auto& Times, int32 N, int32& K, float& F)                // keys around t (clamped at the ends)
	{
		K = 0; F = 0;
		if (N <= 1 || t <= Times(0)) return;
		if (t >= Times(N - 1)) { K = N - 2; F = 1; return; }
		while (K + 1 < N - 1 && Times(K + 1) <= t) ++K;
		const float T0 = Times(K), T1 = Times(K + 1);
		F = T1 > T0 ? (t - T0) / (T1 - T0) : 0;
	};
	int32 K; float F;
	FVector3f T = A.RestT;
	if (A.TK.Num() == 1) T = FVector3f(A.TK[0].Y, A.TK[0].Z, A.TK[0].W);
	else if (A.TK.Num() > 1) { Seg([&](int32 i) { return A.TK[i].X; }, A.TK.Num(), K, F); T = FMath::Lerp(FVector3f(A.TK[K].Y, A.TK[K].Z, A.TK[K].W), FVector3f(A.TK[K + 1].Y, A.TK[K + 1].Z, A.TK[K + 1].W), F); }
	float S = A.RestS;
	if (A.SK.Num() == 1) S = A.SK[0].Y;
	else if (A.SK.Num() > 1) { Seg([&](int32 i) { return A.SK[i].X; }, A.SK.Num(), K, F); S = FMath::Lerp(A.SK[K].Y, A.SK[K + 1].Y, F); }
	float M[3][3];
	if (A.QV.Num() == 1) QuatRows(A.QV[0], M);
	else if (A.QV.Num() > 1) { Seg([&](int32 i) { return A.QT[i]; }, A.QV.Num(), K, F); QuatRows(FQuat4f::Slerp(A.QV[K], A.QV[K + 1], F), M); }   // UNPROVEN (registered): this model reader keeps only times and values of NiTransformData keys, so quadratic / TBC shapes are read as slerp / linear
	else if (A.Eul[0].Num() + A.Eul[1].Num() + A.Eul[2].Num())
	{
		float E[3];
		for (int e = 0; e < 3; ++e)
		{
			const TArray<FVector2f>& Ks = A.Eul[e];
			if (Ks.Num() == 0) E[e] = 0;
			else if (Ks.Num() == 1) E[e] = Ks[0].Y;
			else { Seg([&](int32 i) { return Ks[i].X; }, Ks.Num(), K, F); E[e] = FMath::Lerp(Ks[K].Y, Ks[K + 1].Y, F); }
		}
		EulerRows(E[0], E[1], E[2], M);
	}
	else QuatRows(A.RestQ, M);
	const FNifXf Base = A.Parent >= 0 && A.Parent < Ai ? AnimAt(A.Parent, Seconds, Seq) : FNifXf();
	return Base.Then(A.Pre).Then(Make(T, M, S));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Animation files (.kf). Block layouts: nif.xml (20.2.0.7, bsver 34); evaluation: Gamebryo 2.2 nibsplinecomptransforminterpolator / nibsplinedata (fnv_decomp).
namespace
{
	constexpr float KfInvalid = 1e30f;   // Gamebryo marks a channel "not animated" with -FLT_MAX

	struct FKfReader
	{
		const TArray<uint8>& Bytes; TArray<FString> Types, Strings, BlockTypes; TArray<int64> Start, Size; TBitArray<> Seen;
		FR Block(int32 I) { FR R; if (I >= 0 && I < Start.Num()) { R.D = Bytes.GetData() + Start[I]; R.N = Size[I]; Seen[I] = true; } else R.bBad = true; return R; }
		const FString& Type(int32 I) const { static const FString None; return I >= 0 && I < BlockTypes.Num() ? BlockTypes[I] : None; }
		FString Name(uint32 I) const { return I < uint32(Strings.Num()) ? Strings[I] : FString(); }
	};

	template <class T, class F> void ReadKeyGroup(FR& R, TKfKeys<T>& K, F&& Val)   // KeyGroup<T>: count, key type (when any), keys
	{
		const uint32 N = R.Get<uint32>();
		if (!N || R.bBad) return;
		K.Type = uint8(R.Get<uint32>());
		if (N > 1000000) { R.bBad = true; return; }
		for (uint32 k = 0; k < N && !R.bBad; ++k)
		{
			K.Time.Add(R.Get<float>()); K.Val.Add(Val(R));
			if (K.Type == 2) { K.Fwd.Add(Val(R)); K.Bwd.Add(Val(R)); }
			else if (K.Type == 3) { const float A = R.Get<float>(), B = R.Get<float>(), C = R.Get<float>(); K.Tbc.Add(FVector3f(A, B, C)); }
		}
	}
	float ValF(FR& R) { return R.Get<float>(); }
	FVector3f ValV(FR& R) { return R.V3(); }
	FQuat4f ValQ(FR& R) { const float w = R.Get<float>(), x = R.Get<float>(), y = R.Get<float>(), z = R.Get<float>(); return FQuat4f(x, y, z, w); }

// ---- .kf: float / vector keys
	// Key interval around t (clamped at both ends): returns K, F in 0..1
	void KfSeg(const TArray<float>& Ts, float t, int32& K, float& F)
	{
		const int32 N = Ts.Num(); K = 0; F = 0;
		if (N <= 1 || t <= Ts[0]) return;
		if (t >= Ts[N - 1]) { K = N - 2; F = 1; return; }
		int32 Lo = 0, Hi = N - 1;
		while (Hi - Lo > 1) { const int32 Mid = (Lo + Hi) >> 1; if (Ts[Mid] <= t) Lo = Mid; else Hi = Mid; }
		K = Lo; const float D = Ts[K + 1] - Ts[K]; F = D > 1e-9f ? (t - Ts[K]) / D : 0;
	}

	// ---- key shapes, ported from Gamebryo 2.2 as the game runs it (fnv_decomp\src\staging\blk_00a20000_o2.cpp, gamebryo2.2\corelibs\nianimation\niposkey.cpp, nimain\niquaternion.cpp).
	// Float / vector keys: linear lerp (NiLinPosKey_Interpolate 0x00a2a7f0 area); quadratic (NiBezPosKey / NiBezFloatKey) and TBC (NiTCBPosKey / NiTCBFloatKey) are one cubic Hermite per key
	// interval over the 0..1 interval fraction: value + t * (D0 + t * (3 (V1 - V0) - 2 D0 - D1 + t * (D0 + D1 - 2 (V1 - V0)))), D0 = the key's outgoing tangent (the second stored one: "out"),
	// D1 = the next key's incoming tangent (the first stored one: "in")   // src: NiTCBPosKey_FillDerivedVals 0x00a2b410 (outgoing / incoming terms), NiTCBPosKey_Interpolate 0x00a2af70, EvaluateCubicKey 0x00a27c80, NiBezFloatKey_Interpolate 0x00a26fe0
	// TBC tangents: NiTCBPosKey::CalculateDVals 0x00a2b1d0, NiTCBFloatKey_CalculateDVals 0x00a2c6a0, NiTCBFloatKey_FillDerivedVals 0x00a2c7a0. The three stored floats are tension, continuity, bias in the game's key
	// layout (its member order); nif.xml lists them as t, b, c: where the two differ the game's order is used.
	template <class T> void FillTcb(TKfKeys<T>& K)
	{
		const int32 N = K.Num();
		if (K.Type != 3 || N < 2 || K.Tbc.Num() != N) return;
		K.Fwd.SetNum(N); K.Bwd.SetNum(N);
		auto Calc = [&](int32 i, const T& Prev, const T& Next, float Before, float After)
		{
			const float Ten = K.Tbc[i].X, Con = K.Tbc[i].Y, Bias = K.Tbc[i].Z;
			const T DPrev = K.Val[i] - Prev, DNext = Next - K.Val[i];
			const float HalfT = (1.f - Ten) * 0.5f, A = HalfT * (1.f + Con), B = HalfT * (1.f - Con), Adj = 2.f / (Before + After);
			K.Fwd[i] = (DPrev * (B * (1.f + Bias)) + DNext * (A * (1.f - Bias))) * (Before * Adj);   // inTangent
			K.Bwd[i] = (DPrev * (A * (1.f + Bias)) + DNext * (B * (1.f - Bias))) * (After * Adj);    // outTangent
		};
		Calc(0, K.Val[0] * 2.f - K.Val[1], K.Val[1], 1.f, 1.f);
		for (int32 i = 1; i < N - 1; ++i) Calc(i, K.Val[i - 1], K.Val[i + 1], K.Time[i] - K.Time[i - 1], K.Time[i + 1] - K.Time[i]);
		Calc(N - 1, K.Val[N - 2], K.Val[N - 1] * 2.f - K.Val[N - 2], 1.f, 1.f);
	}
	template <class T> T EvalKeys(const TKfKeys<T>& K, float t)
	{
		if (K.Num() == 1) return K.Val[0];
		int32 I; float F; KfSeg(K.Time, t, I, F);
		const T& A = K.Val[I]; const T& B = K.Val[I + 1];
		if (K.Type == 5) return F >= 1 ? B : A;                              // constant (step) key
		if ((K.Type == 2 || K.Type == 3) && K.Fwd.Num() == K.Num() && K.Bwd.Num() == K.Num())
		{
			const T& D0 = K.Bwd[I]; const T& D1 = K.Fwd[I + 1]; const T Dv = B - A;
			const T C = Dv * 3.f - (D0 * 2.f + D1), D = (D0 + D1) - Dv * 2.f;
			return A + (D0 + (C + D * F) * F) * F;
		}
		return A + (B - A) * F;
	}

// ---- .kf: rotation keys (slerp, squad, TBC)
	// Rotation keys. File quaternions are (w, x, y, z); this reader keeps FQuat4f (x, y, z, w).
	// Rotation interpolation uses Unreal's FQuat4f::Slerp; keys are hemisphere-aligned in FillRot first.
	FQuat4f NiSlerp(float t, const FQuat4f& A, const FQuat4f& B)
	{
		return FQuat4f::Slerp(A, B, t);
	}
	FQuat4f NiConj(const FQuat4f& Q) { return FQuat4f(-Q.X, -Q.Y, -Q.Z, Q.W); }
	FQuat4f NiMul(const FQuat4f& A, const FQuat4f& B) { return A * B; }   // Hamilton product (the game's MultiplyQuaternion)
	// NiQuaternion_Log 0x00a6dc90: (w, v) -> (0, v * acos(w) / sin(acos(w))), acos clamped (NiACos), 1e-3 sin cut-off
	FQuat4f NiLog(const FQuat4f& Q) { const float W = Q.W > -1.f ? (Q.W < 1.f ? FMath::Acos(Q.W) : 0.f) : UE_PI; const float S = FMath::Sin(W); const float C = FMath::Abs(S) < 1e-3f ? 1.f : W / S; return FQuat4f(C * Q.X, C * Q.Y, C * Q.Z, 0.f); }
	// NiQuaternion_Exp 0x00a88970: (0, v) -> (cos |v|, v * sin|v| / |v|), 1e-3 sin cut-off
	FQuat4f NiExp(const FQuat4f& V) { const float A = FMath::Sqrt(V.X * V.X + V.Y * V.Y + V.Z * V.Z); const float S = FMath::Sin(A); const float C = FMath::Abs(S) < 1e-3f ? 1.f : S / A; return FQuat4f(C * V.X, C * V.Y, C * V.Z, FMath::Cos(A)); }
	FQuat4f QScale(const FQuat4f& Q, float S) { return FQuat4f(Q.X * S, Q.Y * S, Q.Z * S, Q.W * S); }
	FQuat4f QAdd(const FQuat4f& A, const FQuat4f& B) { return FQuat4f(A.X + B.X, A.Y + B.Y, A.Z + B.Z, A.W + B.W); }
	FQuat4f QSub(const FQuat4f& A, const FQuat4f& B) { return FQuat4f(A.X - B.X, A.Y - B.Y, A.Z - B.Z, A.W - B.W); }
	// NiQuaternion_Intermediate 0x00a6dd50: the squad control quaternion of key Cur: Cur * Exp(-1/4 (Log(Cur^-1 Next) + Log(Cur^-1 Prev)))  (factor: exe data 0x0109c9e0 = -0.25)
	FQuat4f NiIntermediate(const FQuat4f& Prev, const FQuat4f& Cur, const FQuat4f& Next)
	{
		const FQuat4f Inv = NiConj(Cur);
		return NiMul(Cur, NiExp(QScale(QAdd(NiLog(NiMul(Inv, Next)), NiLog(NiMul(Inv, Prev))), -0.25f)));
	}
	// NiTCBRotKey ComputeTangents (blk_00a20000_o2.cpp 0x00a2beb0): outgoing / incoming control quaternions from tension, continuity, bias and the neighbours' times
	void TcbRotTangents(TKfKeys<FQuat4f>& K, int32 i, int32 iPrev, int32 iNext)
	{
		const FQuat4f& Q = K.Val[i];
		const FQuat4f LogPrev = NiLog(NiMul(NiConj(K.Val[iPrev]), Q)), LogNext = NiLog(NiMul(NiConj(Q), K.Val[iNext]));
		const float InvDelta = 1.f / (K.Time[iNext] - K.Time[iPrev]);
		const float Ten = 1.f - K.Tbc[i].X, ContMinus = 1.f - K.Tbc[i].Y, ContPlus = 1.f + K.Tbc[i].Y, BiasMinus = 1.f - K.Tbc[i].Z, BiasPlus = 1.f + K.Tbc[i].Z;
		float F = (K.Time[i] - K.Time[iPrev]) * InvDelta;
		const FQuat4f Out = QAdd(QScale(LogNext, F * Ten * ContMinus * BiasMinus), QScale(LogPrev, F * Ten * ContPlus * BiasPlus));
		K.Bwd[i] = NiMul(Q, NiExp(QScale(QSub(Out, LogNext), 0.5f)));                // outgoing tangent
		F = (K.Time[iNext] - K.Time[i]) * InvDelta;
		const FQuat4f In = QAdd(QScale(LogNext, F * Ten * ContPlus * BiasMinus), QScale(LogPrev, F * Ten * ContMinus * BiasPlus));
		K.Fwd[i] = NiMul(Q, NiExp(QScale(QSub(LogPrev, In), 0.5f)));                 // incoming tangent
	}
	// FillDerivedVals for rotation keys: NiRotKey_FillDerivedVals 0x00a28ab0 (same hemisphere + w clamp), then NiBezRotKey_FillDerivedVals 0x00a28dc0 (quadratic: Fwd = Bwd = intermediate) or
	// NiTCBRotKey_FillDerivedVals 0x00a2c130 (TBC). Euler (type 4) keys are float keys per axis and are filled as floats.
	void FillRot(TKfKeys<FQuat4f>& K)
	{
		const int32 N = K.Num();
		if (K.Type == 4 || N < 2) return;
		for (int32 i = 0; i + 1 < N; ++i) if (K.Val[i].X * K.Val[i + 1].X + K.Val[i].Y * K.Val[i + 1].Y + K.Val[i].Z * K.Val[i + 1].Z + K.Val[i].W * K.Val[i + 1].W < 0.f) K.Val[i + 1] = QScale(K.Val[i + 1], -1.f);
		for (int32 i = 0; i < N; ++i) K.Val[i].W = FMath::Clamp(K.Val[i].W, -1.f, 1.f);
		if (K.Type == 2)
		{
			K.Fwd.SetNum(N); K.Bwd.SetNum(N);
			for (int32 i = 0; i < N; ++i) K.Fwd[i] = K.Bwd[i] = NiIntermediate(K.Val[FMath::Max(i - 1, 0)], K.Val[i], K.Val[FMath::Min(i + 1, N - 1)]);
		}
		else if (K.Type == 3 && K.Tbc.Num() == N)
		{
			K.Fwd.SetNum(N); K.Bwd.SetNum(N);
			for (int32 i = 0; i < N; ++i) TcbRotTangents(K, i, FMath::Max(i - 1, 0), FMath::Min(i + 1, N - 1));
		}
	}
	// Squad(t, q0, a0, a1, q1) = Slerp(2 t (1 - t), Slerp(t, q0, q1), Slerp(t, a0, a1)): NiQuaternion_Squad 0x00a6e430. The key functions that call it for quadratic / TBC rotation keys are reached through
	// the game's key function tables (not named in the decompile): that those keys play through Squad with these control quaternions follows from the key layouts (documented Gamebryo design, not proven from a call site).
	FQuat4f EvalQuat(const TKfKeys<FQuat4f>& K, float t)
	{
		if (K.Num() == 1) return K.Val[0];
		int32 I; float F; KfSeg(K.Time, t, I, F);
		const FQuat4f& A = K.Val[I]; const FQuat4f& B = K.Val[I + 1];
		if (K.Type == 5) return F >= 1 ? B : A;
		if ((K.Type == 2 || K.Type == 3) && K.Fwd.Num() == K.Num() && K.Bwd.Num() == K.Num())
			return NiSlerp(2.f * F * (1.f - F), NiSlerp(F, A, B), NiSlerp(F, K.Bwd[I], K.Fwd[I + 1]));
		return NiSlerp(F, A, B);
	}

// ---- .kf: B-spline channels
	// Uniform clamped cubic B-spline (NiBSplineBasis<float,3>): N control points, knots 0,0,0,0, 1/(N-3) .. (N-4)/(N-3), 1,1,1,1. Min = first control point, W = its 4 weights.
	void SplineBasis(int32 N, float U, int32& Min, float W[4])
	{
		const int32 D = FMath::Min(3, N - 1);
		for (int32 i = 0; i < 4; ++i) W[i] = 0;
		if (D < 0) { Min = 0; return; }
		auto Knot = [&](int32 i) { return i <= D ? 0.f : i >= N ? 1.f : float(i - D) / float(N - D); };
		U = FMath::Clamp(U, 0.f, 1.f);
		int32 S = D; while (S < N - 1 && U >= Knot(S + 1)) ++S;                  // span with Knot(S) <= U < Knot(S+1); U = 1 stays in the last span
		float B[4] = {1, 0, 0, 0}, Left[4] = {0, 0, 0, 0}, Right[4] = {0, 0, 0, 0};   // Cox-de Boor, the D + 1 non-zero basis functions of the span
		for (int32 j = 1; j <= D; ++j)
		{
			Left[j] = U - Knot(S + 1 - j); Right[j] = Knot(S + j) - U;
			float Saved = 0;
			for (int32 r = 0; r < j; ++r)
			{
				const float Den = Right[r + 1] + Left[j - r], Tmp = Den > 1e-12f ? B[r] / Den : 0;
				B[r] = Saved + Right[r + 1] * Tmp; Saved = Left[j - r] * Tmp;
			}
			B[j] = Saved;
		}
		Min = S - D;
		for (int32 i = 0; i <= D; ++i) W[i] = B[i];
	}
	// @fnv 0x00a526b0 NiBSplineData::CalculateSplineValue: value[j] = sum over the 4 control points of weight x decompressed short; short = Spline[Handle + Dim * (Min + i) + j];
	// decompressed = short / 32767 * HalfRange + Offset (@fnv 0x00a89650 NiCompUtility::DecompressFloatArray)
	bool SplineValue(const TArray<int16>& Cp, int32 NumCP, uint32 Handle, int32 Dim, float Off, float Half, float Time01, float* Out)
	{
		if (Handle >= 0xFFFFu || NumCP < 1) return false;   // the handle is a ushort in the game (0xFFFF = channel not in the spline; checked in the files)
		int32 Min; float W[4]; SplineBasis(NumCP, Time01, Min, W);
		for (int32 j = 0; j < Dim; ++j) Out[j] = 0;
		for (int32 i = 0; i < 4; ++i)
		{
			if (W[i] == 0) continue;
			const int64 Base = int64(Handle) + int64(Dim) * (Min + i);
			if (Base < 0 || Base + Dim > Cp.Num()) return false;
			for (int32 j = 0; j < Dim; ++j) Out[j] += W[i] * (float(Cp[Base + j]) / 32767.f * Half + Off);
		}
		return true;
	}
	// NiBSplineTransformInterpolator (the plain float control points): the same weights over NiBSplineData's float array, no offset / range (nif.xml NiBSplineData; the evaluation is the compact path's without its decompression step)
	bool SplineValueF(const TArray<float>& Cp, int32 NumCP, uint32 Handle, int32 Dim, float Time01, float* Out)
	{
		if (Handle >= 0xFFFFu || NumCP < 1) return false;
		int32 Min; float W[4]; SplineBasis(NumCP, Time01, Min, W);
		for (int32 j = 0; j < Dim; ++j) Out[j] = 0;
		for (int32 i = 0; i < 4; ++i)
		{
			if (W[i] == 0) continue;
			const int64 Base = int64(Handle) + int64(Dim) * (Min + i);
			if (Base < 0 || Base + Dim > Cp.Num()) return false;
			for (int32 j = 0; j < Dim; ++j) Out[j] += W[i] * Cp[Base + j];
		}
		return true;
	}
}

// ---- .kf: FKfSeq::Sample (one track at a time) and FKf::Parse
// Local transform of track I at key time T; see FKfSeq in NifFile.h.
// @fnv 0x00a50f60 NiBSplineCompTransformInterpolator::Update (spline channels); NiTransformInterpolator::Update for key channels
void FKfSeq::Sample(int32 I, float T, FVector3f& OutPos, FQuat4f& OutRot, float& OutScale, uint8& Mask) const
{
	Mask = 0;
	if (!Tracks.IsValidIndex(I)) return;
	const FKfTrack& K = Tracks[I];
	if (!K.bTransform) return;
	const float U = K.SStop > K.SStart ? (T - K.SStart) / (K.SStop - K.SStart) : 0.f;
	float V[4];
	if (K.bSpline && K.bSplineF)
	{
		if (SplineValueF(SplineF, K.NumCP, K.TH, 3, U, V)) { OutPos = FVector3f(V[0], V[1], V[2]); Mask |= 1; }
		if (SplineValueF(SplineF, K.NumCP, K.RH, 4, U, V))
		{
			OutRot = FQuat4f(V[1], V[2], V[3], V[0]).GetNormalized();
			if (OutRot.W < 0) OutRot = FQuat4f(-OutRot.X, -OutRot.Y, -OutRot.Z, -OutRot.W);
			Mask |= 2;
		}
		if (SplineValueF(SplineF, K.NumCP, K.SH, 1, U, V)) { OutScale = V[0]; Mask |= 4; }
	}
	else if (K.bSpline)
	{
		if (SplineValue(Spline, K.NumCP, K.TH, 3, K.Off[0], K.Off[1], U, V)) { OutPos = FVector3f(V[0], V[1], V[2]); Mask |= 1; }
		if (SplineValue(Spline, K.NumCP, K.RH, 4, K.Off[2], K.Off[3], U, V))
		{
			OutRot = FQuat4f(V[1], V[2], V[3], V[0]).GetNormalized();
			if (OutRot.W < 0) OutRot = FQuat4f(-OutRot.X, -OutRot.Y, -OutRot.Z, -OutRot.W);   // EnsureCanonicalSign
			Mask |= 2;
		}
		if (SplineValue(Spline, K.NumCP, K.SH, 1, K.Off[4], K.Off[5], U, V)) { OutScale = V[0]; Mask |= 4; }
	}
	if (!(Mask & 1)) { if (K.Pos.Num()) { OutPos = EvalKeys(K.Pos, T); Mask |= 1; } else if (FMath::Abs(K.PoseT.X) < KfInvalid) { OutPos = K.PoseT; Mask |= 1; } }
	if (!(Mask & 2))
	{
		if (K.Rot.Type == 4 || K.Euler[0].Num() + K.Euler[1].Num() + K.Euler[2].Num() > 0)
		{
			float E[3]; for (int e = 0; e < 3; ++e) E[e] = K.Euler[e].Num() ? EvalKeys(K.Euler[e], T) : 0.f;
			OutRot = (FQuat4f(FVector3f(0, 0, 1), E[2]) * FQuat4f(FVector3f(0, 1, 0), E[1]) * FQuat4f(FVector3f(1, 0, 0), E[0])).GetNormalized(); Mask |= 2;   // Rz * Ry * Rx (checked against node turns in the model reader)
		}
		else if (K.Rot.Num()) { OutRot = EvalQuat(K.Rot, T); Mask |= 2; }
		else if (FMath::Abs(K.PoseQ.W) < KfInvalid && FMath::Abs(K.PoseQ.X) < KfInvalid) { OutRot = K.PoseQ; Mask |= 2; }
	}
	if (!(Mask & 4)) { if (K.Scale.Num()) { OutScale = EvalKeys(K.Scale, T); Mask |= 4; } else if (FMath::Abs(K.PoseS) < KfInvalid) { OutScale = K.PoseS; Mask |= 4; } }
}

int64 FKf::TotalKeys() const
{
	int64 N = 0;
	for (const FKfSeq& S : Seqs) for (const FKfTrack& T : S.Tracks) { N += T.KeyCount(); if (T.bSpline) N += int64(T.NumCP) * ((T.TH < 0xFFFFu) + (T.RH < 0xFFFFu) + (T.SH < 0xFFFFu)); }
	return N;
}

bool FKf::Parse(const TArray<uint8>& Bytes, FString& Error)
{
	FR R{Bytes.GetData(), Bytes.Num()};
	int64 E = 0; while (E < 64 && E < R.N && R.D[E] != '\n') ++E;
	if (!FString::ConstructFromPtrSize((const ANSICHAR*)R.D, E).StartsWith(TEXT("Gamebryo File Format"))) { Error = TEXT("not a nif"); return false; }
	R.P = E + 1;
	const uint32 Version = R.Get<uint32>(); R.Get<uint8>();
	const uint32 User = R.Get<uint32>(), Blocks = R.Get<uint32>();
	if (Version != 0x14020007 || User < 3) { Error = FString::Printf(TEXT("version %08X user %u"), Version, User); return false; }
	BsVersion = R.Get<uint32>();
	R.Str(R.Get<uint8>());
	if (BsVersion < 131) R.Str(R.Get<uint8>());
	R.Str(R.Get<uint8>());
	if (BsVersion >= 103) R.Str(R.Get<uint8>());
	if (BsVersion != 83 && BsVersion != 100 && !(BsVersion >= 21 && BsVersion <= 34)) { Error = FString::Printf(TEXT("bs version %u"), BsVersion); return false; }
	FKfReader K{Bytes};
	const uint32 NT = R.Get<uint16>();
	for (uint32 i = 0; i < NT && !R.bBad; ++i) K.Types.Add(R.Sized());
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) { const uint16 Ti = R.Get<uint16>() & 0x7FFF; K.BlockTypes.Add(Ti < K.Types.Num() ? K.Types[Ti] : FString()); }
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) K.Size.Add(R.Get<uint32>());
	const uint32 NS = R.Get<uint32>(); R.Get<uint32>();
	for (uint32 i = 0; i < NS && !R.bBad; ++i) K.Strings.Add(R.Sized());
	R.Skip(int64(R.Get<uint32>()) * 4);
	if (R.bBad) { Error = TEXT("header cut short"); return false; }
	int64 P = R.P;
	for (uint32 i = 0; i < Blocks; ++i) { K.Start.Add(P); P += K.Size[i]; }
	if (P > R.N) { Error = TEXT("blocks run past the end"); return false; }
	K.Seen.Init(false, Blocks);

	auto KindOf = [&](const TCHAR* Ch, uint8 Type)
	{
		static const TCHAR* Names[] = {TEXT("none"), TEXT("linear"), TEXT("quadratic"), TEXT("tbc"), TEXT("xyz"), TEXT("const")};
		KeyKinds.FindOrAdd(FString::Printf(TEXT("%s %s"), Ch, Type < 6 ? Names[Type] : TEXT("?")))++;
	};
	for (int32 B = 0; B < K.BlockTypes.Num(); ++B)
	{
		if (K.BlockTypes[B] != TEXT("NiControllerSequence")) continue;
		FR S = K.Block(B);
		FKfSeq& Q = Seqs.AddDefaulted_GetRef();
		Q.Name = K.Name(S.Get<uint32>());
		if (bNamesOnly) continue;
		const uint32 NB = S.Get<uint32>(); S.Get<uint32>();
		struct FCb { int32 Interp = -1, Ctrl = -1; uint8 Pri = 0; FString Node, Prop, CType, CId, IId; };
		TArray<FCb> Cbs;
		if (NB > 100000) { Error = TEXT("sequence with too many controlled blocks"); return false; }
		for (uint32 i = 0; i < NB && !S.bBad; ++i)
		{
			FCb C; C.Interp = S.Get<int32>(); C.Ctrl = S.Get<int32>(); C.Pri = S.Get<uint8>();
			C.Node = K.Name(S.Get<uint32>()); C.Prop = K.Name(S.Get<uint32>()); C.CType = K.Name(S.Get<uint32>()); C.CId = K.Name(S.Get<uint32>()); C.IId = K.Name(S.Get<uint32>());
			Cbs.Add(MoveTemp(C));
		}
		Q.Weight = S.Get<float>(); const int32 TextKeys = S.Get<int32>(); Q.Cycle = S.Get<uint32>(); Q.Freq = S.Get<float>(); Q.Start = S.Get<float>(); Q.Stop = S.Get<float>();
		S.Get<int32>(); Q.AccumRoot = K.Name(S.Get<uint32>());
		if (S.bBad) { Error = FString::Printf(TEXT("sequence %d cut short"), B); return false; }
		if (K.Type(TextKeys) == TEXT("NiTextKeyExtraData"))
		{
			FR T = K.Block(TextKeys); T.Get<uint32>(); const uint32 NK = T.Get<uint32>();
			for (uint32 k = 0; k < NK && !T.bBad; ++k) { FNif::FTextKey& Tk = Q.Keys.AddDefaulted_GetRef(); Tk.Time = T.Get<float>(); Tk.Text = K.Name(T.Get<uint32>()); }
			if (T.bBad) { Error = TEXT("text keys cut short"); return false; }
		}
		int32 SplineBlock = -1;
		for (const FCb& C : Cbs)
		{
			FKfTrack& T = Q.Tracks.AddDefaulted_GetRef();
			T.Node = C.Node; T.Property = C.Prop; T.CtrlType = C.CType; T.CtrlId = C.CId; T.InterpId = C.IId; T.Priority = C.Pri; T.Interp = K.Type(C.Interp);
			FR I = K.Block(C.Interp);
			if (T.Interp == TEXT("NiTransformInterpolator"))
			{
				T.bTransform = true; T.PoseT = I.V3(); T.PoseQ = ValQ(I); T.PoseS = I.Get<float>();
				const int32 Data = I.Get<int32>();
				T.SStart = Q.Start; T.SStop = Q.Stop;
				if (I.bBad || I.P != I.N) { Error = TEXT("NiTransformInterpolator size"); return false; }
				if (K.Type(Data) == TEXT("NiTransformData"))
				{
					FR D = K.Block(Data);
					const uint32 NR = D.Get<uint32>();
					if (NR)
					{
						T.Rot.Type = uint8(D.Get<uint32>());
						if (T.Rot.Type != 4)
						{
							if (NR > 1000000) D.bBad = true;
							for (uint32 k = 0; k < NR && !D.bBad; ++k)
							{
								T.Rot.Time.Add(D.Get<float>()); T.Rot.Val.Add(ValQ(D));
								if (T.Rot.Type == 3) { const float A = D.Get<float>(), Bb = D.Get<float>(), Cc = D.Get<float>(); T.Rot.Tbc.Add(FVector3f(A, Bb, Cc)); }
							}
						}
						else for (int e = 0; e < 3; ++e) ReadKeyGroup(D, T.Euler[e], ValF);
					}
					ReadKeyGroup(D, T.Pos, ValV);
					ReadKeyGroup(D, T.Scale, ValF);
					if (D.bBad || D.P != D.N) { Error = FString::Printf(TEXT("NiTransformData %d size (read %lld of %lld)"), Data, D.P, D.N); return false; }
					FillRot(T.Rot); FillTcb(T.Pos); FillTcb(T.Scale); for (int e = 0; e < 3; ++e) FillTcb(T.Euler[e]);   // FillDerivedVals as the game runs it on load
					if (T.Rot.Num()) KindOf(TEXT("rot"), T.Rot.Type);
					if (T.Euler[0].Num() + T.Euler[1].Num() + T.Euler[2].Num()) KindOf(TEXT("rot"), 4);
					if (T.Pos.Num()) KindOf(TEXT("pos"), T.Pos.Type);
					if (T.Scale.Num()) KindOf(TEXT("scale"), T.Scale.Type);
				}
				else if (Data >= 0) { Error = FString::Printf(TEXT("transform data is %s"), *K.Type(Data)); return false; }
			}
			else if (T.Interp == TEXT("NiBSplineCompTransformInterpolator") || T.Interp == TEXT("NiBSplineTransformInterpolator"))   // the second keeps plain float control points (nif.xml: the same fields without the six offsets / ranges)
			{
				const bool bComp = T.Interp == TEXT("NiBSplineCompTransformInterpolator");
					T.bTransform = true; T.bSpline = true; T.bSplineF = !bComp;
				T.SStart = I.Get<float>(); T.SStop = I.Get<float>();
				const int32 Sp = I.Get<int32>(), Ba = I.Get<int32>();
				T.PoseT = I.V3(); T.PoseQ = ValQ(I); T.PoseS = I.Get<float>();
				T.TH = I.Get<uint32>(); T.RH = I.Get<uint32>(); T.SH = I.Get<uint32>();
				if (bComp) for (float& F : T.Off) F = I.Get<float>();
				if (I.bBad || I.P != I.N) { Error = FString::Printf(TEXT("%s size"), *T.Interp); return false; }
				if (SplineBlock < 0 && K.Type(Sp) == TEXT("NiBSplineData"))
				{
					SplineBlock = Sp; FR D = K.Block(Sp);
					const uint32 NF = D.Get<uint32>();                                // float control points (NiBSplineTransformInterpolator); the compact interpolator uses the shorts after them
						if (NF > 50000000 || D.bBad) { Error = TEXT("NiBSplineData size"); return false; }
						Q.SplineF.SetNumUninitialized(NF);
						for (uint32 c = 0; c < NF && !D.bBad; ++c) Q.SplineF[c] = D.Get<float>();
					const uint32 NC = D.Get<uint32>();
					if (NC > 50000000 || D.bBad) { Error = TEXT("NiBSplineData size"); return false; }
					Q.Spline.SetNumUninitialized(NC);
					for (uint32 c = 0; c < NC && !D.bBad; ++c) Q.Spline[c] = D.Get<int16>();
					if (D.bBad) { Error = TEXT("NiBSplineData cut short"); return false; }
				}
				else if (Sp != SplineBlock) { Error = TEXT("sequence with two spline data blocks"); return false; }   // one spline data block per sequence in every game file (the Actors check reports a failure otherwise)
				if (K.Type(Ba) == TEXT("NiBSplineBasisData")) { FR D = K.Block(Ba); T.NumCP = int32(D.Get<uint32>()); }
				KeyKinds.FindOrAdd(TEXT("spline"))++;
			}
			else if (T.Interp == TEXT("NiFloatInterpolator"))
			{
				T.PoseF = I.Get<float>(); const int32 Data = I.Get<int32>();
				if (K.Type(Data) == TEXT("NiFloatData")) { FR D = K.Block(Data); ReadKeyGroup(D, T.Float, ValF); FillTcb(T.Float); if (D.bBad || D.P != D.N) { Error = TEXT("NiFloatData size"); return false; } if (T.Float.Num()) KindOf(TEXT("float"), T.Float.Type); }
			}
			else if (T.Interp == TEXT("NiBoolInterpolator"))
			{
				T.bBool = true; T.PoseB = I.Get<uint8>(); const int32 Data = I.Get<int32>();   // kept for the NiVisController tracks (ANvActor::TickAnimObjects)
				if (K.Type(Data) == TEXT("NiBoolData")) { FR D = K.Block(Data); TKfKeys<uint8>& Bk = T.Bool; ReadKeyGroup(D, Bk, [](FR& X) { return X.Get<uint8>(); }); if (D.bBad || D.P != D.N) { Error = TEXT("NiBoolData size"); return false; } if (Bk.Num()) KindOf(TEXT("bool"), Bk.Type); }
			}
			else if (C.Interp >= 0) K.Seen[C.Interp] = false;                        // another interpolator kind: left in NotRead
		}
	}
	for (int32 B = 0; B < K.BlockTypes.Num(); ++B) if (!K.Seen[B]) NotRead.FindOrAdd(K.BlockTypes[B])++;
	if (R.bBad) { Error = TEXT("cut short"); return false; }
	return true;
}

// ---- the no-guessing list for this reader (Check-Reader.ps1 -Check Unproven prints it)
static FNvUnproven U_KfNotBuilt(TEXT("Animation"), TEXT("kf blocks not decoded: NiPoint3Interpolator, NiBSplineCompPoint3Interpolator, NiBSplineCompFloatInterpolator, BSRotAccumTransfInterpolator, BSTreadTransfInterpolator, BSAnimNotes, NiBoolTimelineInterpolator"),
	TEXT("searched: gamebryo2.2\\corelibs\\nianimation (nibsplinecomppoint3interpolator.cpp, nibsplinecompfloatinterpolator.cpp, nipoint3interpolator.cpp, bsrotaccumtransfinterpolator.cpp, bstreadtransfinterpolator.cpp, bsanimnote.cpp, nibooltimelineinterpolator.cpp) have the update code but they drive floats, colours, extra data or the accumulation turn, not bone poses; no stream layout (nif.xml) was copied in. They stay in the skipped list of the Actors check, never applied. NiBSplineTransformInterpolator (bone poses) is built."));
static FNvUnproven U_KfOld(TEXT("Animation"), TEXT("the 6 old-version .kf files (NIF 20.0.0.4 / bs version 14: eatidle, pistolvariant01, siidle, talk_handsatside_*)"),
	TEXT("searched: nioldanimationconverter.cpp (the game converts them on load); the old stream has no string table and other block layouts. Not read: those 6 clips are left out of the file set of their folder (the set builder cannot name their group)."));
static FNvUnproven U_FnifAnimShapes(TEXT("Nif"), TEXT("key shapes of model controllers (NiTransformData of NiTransformController in static models) and shader float tracks (FNifAnim, FNifTrack): quadratic / TBC keys read as linear / slerp"),
	TEXT("searched: the reader keeps only times and values for these; the kf (actor) reader keeps the shapes and has the faithful Gamebryo curves. Needs the model parser to keep TKfKeys."));
static FNvUnproven U_FxRules(TEXT("Nif"), TEXT("particle / effect rules read off the files, not from code: mean of the birth-rate keys, the first looping sequence of a placed effect, skinned emitter shapes placed by their node, BSPSysInheritVelocityModifier object, planar collider width / height as full sizes"),
	TEXT("searched: gamebryo2.2\\corelibs\\niparticle (nipsysplanarcollider.cpp stores width / height at +0x30 / +0x34 and two 0.5 values at +0x50 / +0x54, the squared-bound derivation is not in the decompile), MSTT start code (not found). Kept as they were: effects only, no actor depends on them."));

// ---- Headless check (-Check Nif)
// Headless check (Check-Reader.ps1 -Check Nif): parses every meshes/**/*.nif the game data lists (or every Nth with -NifSample=N) and reports
// totals, the first 50 failures, every block type seen with how many of its blocks no reader opened (skipped, by name), and decode self-checks.
namespace
{
	bool NifCheck(UNvGameReader& Reader, const FString& Params, FString& Report)
	{
		const double T0 = FPlatformTime::Seconds();
		int32 Sample = 1; FParse::Value(*Params, TEXT("NifSample="), Sample); Sample = FMath::Max(1, Sample);
		TArray<FString> All = Reader.ListAssets(TEXT("meshes/"));
		TArray<FString> Files; int32 Seen = 0;
		for (const FString& A : All) if (A.EndsWith(TEXT(".nif"), ESearchCase::IgnoreCase) && (Seen++ % Sample) == 0) Files.Add(A);
		Files.Sort();
		int32 Ok = 0, Failed = 0, Fallout = 0, Skyrim = 0; int64 Shapes = 0, Skinned = 0, Tris = 0, Hit = 0, NoTex = 0, BadIndex = 0, NoNormal = 0, WithAlpha = 0, TwoSided = 0, Bodies = 0, Joints = 0;
		TArray<FString> Fails; TMap<FString, int32> FailKinds;
		TMap<FString, int64> Count, Skipped, Notes, HitNotes, Shaders, NoTexBy;
		TMap<uint32, int32> BsVersions;
		TMap<int32, int32> MarkNums, MarkTypes; int32 MarkModels = 0;   // furniture markers: marker number (-1 = Skyrim layout) and class (1 sit, 2 sleep, 0 other)
		for (int32 i = 0; i < Files.Num(); ++i)
		{
			if (i && i % 2000 == 0) UE_LOG(LogTemp, Display, TEXT("Nif check %d / %d"), i, Files.Num());
			TArray<uint8> Bytes; FString Err;
			if (!Reader.ReadAsset(Files[i], Bytes, Err)) { ++Failed; if (Fails.Num() < 50) Fails.Add(Files[i] + TEXT(": read: ") + Err); FailKinds.FindOrAdd(TEXT("read: ") + Err)++; continue; }
			FNif N;
			if (!N.Parse(Bytes, Err)) { ++Failed; if (Fails.Num() < 50) Fails.Add(Files[i] + TEXT(": ") + Err); FailKinds.FindOrAdd(Err.Left(24))++; continue; }
			++Ok; BsVersions.FindOrAdd(N.BsVersion)++; (N.IsFallout() ? Fallout : Skyrim)++;
			for (const FString& T : N.BlockTypes) Count.FindOrAdd(T)++;
			for (const TPair<FString, int32>& P : N.NotRead) Skipped.FindOrAdd(P.Key) += P.Value;
			for (const TPair<FString, int32>& P : N.FxNotes) { FString K = P.Key; int32 Cut; if (K.FindChar(TEXT(':'), Cut) && K.Contains(TEXT("size: read"))) K = K.Left(K.Find(TEXT(" size: read"))) + TEXT(" size mismatch"); Notes.FindOrAdd(K) += P.Value; }
			for (const TPair<FString, int32>& P : N.HitNotes) HitNotes.FindOrAdd(P.Key) += P.Value;
			Hit += N.Hit.Num() / 3; Bodies += N.Bodies.Num(); Joints += N.Joints.Num();
			if (N.Markers.Num()) { ++MarkModels; for (const FNif::FMarker& M : N.Markers) { MarkNums.FindOrAdd(M.bFallout ? int32(M.Number) : -1)++; MarkTypes.FindOrAdd(M.Type)++; } }
			for (const FNifShape& S : N.Shapes)
			{
				++Shapes; Tris += S.Index.Num() / 3; if (S.bSkinned) ++Skinned; if (S.bAlpha) ++WithAlpha; if (S.bTwoSided) ++TwoSided;
				if (!S.Shader.IsEmpty()) Shaders.FindOrAdd(S.Shader)++;
				bool bTex = false; for (const FString& T : S.Textures) bTex |= !T.IsEmpty();
				if (!bTex) { ++NoTex; NoTexBy.FindOrAdd(S.Shader.IsEmpty() ? FString(TEXT("(no shader property)")) : S.Shader)++; }
				if (S.Normal.Num() != S.Pos.Num()) ++NoNormal;
				for (uint32 Ix : S.Index) if (Ix >= uint32(S.Pos.Num())) { ++BadIndex; break; }
			}
		}
		const double Pct = Files.Num() ? 100.0 * Ok / Files.Num() : 0.0;
		Report += FString::Printf(TEXT("NIF check%s\nfiles %d (of %d listed .nif; sample 1 in %d)\nparsed OK %d (%.2f%%)\nfailed %d\nFallout-stream files %d, Skyrim-stream files %d\ntime %.1fs\n"), Sample > 1 ? TEXT(" (SAMPLED)") : TEXT(""), Files.Num(), Seen, Sample, Ok, Pct, Failed, Fallout, Skyrim, FPlatformTime::Seconds() - T0);
		Report += TEXT("bs versions:"); for (const TPair<uint32, int32>& P : BsVersions) Report += FString::Printf(TEXT(" %u x%d"), P.Key, P.Value); Report += TEXT("\n");
		MarkNums.KeySort([](int32 A, int32 B) { return A < B; }); Report += FString::Printf(TEXT("furniture markers: %d models have some; by marker number (Fallout):"), MarkModels); for (const TPair<int32, int32>& P : MarkNums) Report += FString::Printf(TEXT(" %d x%d"), P.Key, P.Value); Report += TEXT("; by class (1 sit, 2 sleep, 0 other):"); for (const TPair<int32, int32>& P : MarkTypes) Report += FString::Printf(TEXT(" %d x%d"), P.Key, P.Value); Report += TEXT("\n");
		Report += FString::Printf(TEXT("\nshapes %lld (skinned %lld, alpha prop %lld, two sided %lld), triangles %lld, no texture %lld, normals missing %lld, shapes with an index past the points %lld\nhavok: %lld triangles, %lld bodies, %lld joints\n"), Shapes, Skinned, WithAlpha, TwoSided, Tris, NoTex, NoNormal, BadIndex, Hit, Bodies, Joints);
		Report += TEXT("\nFAILURE KINDS\n"); FailKinds.ValueSort([](int32 A, int32 B) { return A > B; }); for (const TPair<FString, int32>& P : FailKinds) Report += FString::Printf(TEXT("  %6d  %s\n"), P.Value, *P.Key);
		Report += TEXT("\nFIRST FAILURES (up to 50)\n"); for (const FString& F : Fails) Report += TEXT("  ") + F + TEXT("\n");
		Report += TEXT("\nBLOCK TYPES (blocks seen / blocks no reader opened; decoded = every block was opened by a reader (controllers: header only), partial = some, skipped = none; skipped blocks are stepped over by their stored size)\n");
		TArray<FString> Names; Count.GetKeys(Names); Names.Sort([&](const FString& A, const FString& B) { return Count[A] > Count[B]; });
		for (const FString& T : Names)
		{
			const int64 C = Count[T], Sk = Skipped.FindRef(T);
			Report += FString::Printf(TEXT("  %-40s %9lld  skipped %9lld  %s\n"), *T, C, Sk, Sk == 0 ? TEXT("decoded") : Sk >= C ? TEXT("SKIPPED") : TEXT("partial"));
		}
		Report += TEXT("\nNOTES FROM THE WALK (ownership gaps: node kinds read as plain nodes, size self-checks that failed, effects not decoded)\n");
		TArray<FString> Gap; Skipped.GetKeys(Gap); for (const FString& G : Gap) if (G.EndsWith(TEXT("(own fields)"))) Report += FString::Printf(TEXT("  %-60s %lld\n"), *G, Skipped[G]);
		Notes.KeySort([](const FString& A, const FString& B) { return A < B; }); for (const TPair<FString, int64>& P : Notes) Report += FString::Printf(TEXT("  %-60s %lld\n"), *P.Key, P.Value);
		Report += TEXT("\nHAVOK NOTES (collision parts not turned into triangles, or self-checks that failed)\n");
		HitNotes.KeySort([](const FString& A, const FString& B) { return A < B; }); for (const TPair<FString, int64>& P : HitNotes) Report += FString::Printf(TEXT("  %-60s %lld\n"), *P.Key, P.Value);
		Report += TEXT("\nSHAPES WITHOUT A TEXTURE, BY SHADER\n"); for (const TPair<FString, int64>& P : NoTexBy) Report += FString::Printf(TEXT("  %-40s %lld\n"), *P.Key, P.Value);
		Report += TEXT("\nSHADER PROPERTIES ON SHAPES\n"); for (const TPair<FString, int64>& P : Shaders) Report += FString::Printf(TEXT("  %-40s %lld\n"), *P.Key, P.Value);
		// ---- -Skyrim=<Skyrim Data folder>: 500 evenly spread models of "Skyrim - Meshes0.bsa" through FNif (the Skyrim stream readers were not re-tested after the New Vegas changes). Informational: does not change PASS / FAIL.
		FString SkyData;
		if (FParse::Value(*Params, TEXT("Skyrim="), SkyData))
		{
			Report += FString::Printf(TEXT("\nSKYRIM SAMPLE (%s)\n"), *SkyData);
			FBsa Bsa;
			if (!Bsa.Open(SkyData / TEXT("Skyrim - Meshes0.bsa"))) Report += TEXT("could not open Skyrim - Meshes0.bsa there: sample not run\n");
			else
			{
				TArray<FString> Nifs; for (const FString& N : Bsa.Names) if (N.EndsWith(TEXT(".nif"))) Nifs.Add(N);
				Nifs.Sort();
				const int32 Want = FMath::Min(500, Nifs.Num()), Step = FMath::Max(1, Nifs.Num() / FMath::Max(1, Want));
				int32 Tried = 0, SOk = 0; int64 SShapes = 0, STris = 0, SSkinned = 0, SNoTex = 0; TMap<FString, int32> SFail, SVers; TArray<FString> SFirst;
				for (int32 i = 0; i < Nifs.Num() && Tried < Want; i += Step)
				{
					++Tried; TArray<uint8> Bytes; FNif N; FString E;
					if (!Bsa.Read(Nifs[i], Bytes)) { SFail.FindOrAdd(TEXT("read from the archive"))++; if (SFirst.Num() < 10) SFirst.Add(Nifs[i] + TEXT(": archive read")); continue; }
					if (!N.Parse(Bytes, E)) { SFail.FindOrAdd(E.Left(30))++; if (SFirst.Num() < 10) SFirst.Add(Nifs[i] + TEXT(": ") + E); continue; }
					++SOk; SVers.FindOrAdd(FString::FromInt(int32(N.BsVersion)))++;
					for (const FNifShape& S : N.Shapes) { ++SShapes; STris += S.Index.Num() / 3; SSkinned += S.bSkinned; bool bT = false; for (const FString& T : S.Textures) bT |= !T.IsEmpty(); SNoTex += !bT; }
				}
				Report += FString::Printf(TEXT("archive models %d, sampled %d (every %d-th), parsed OK %d (%.1f%%), failed %d\nshapes %lld, triangles %lld, skinned %lld, shapes with no texture %lld\nbs versions:"), Nifs.Num(), Tried, Step, SOk, Tried ? 100.0 * SOk / Tried : 0.0, Tried - SOk, SShapes, STris, SSkinned, SNoTex);
				for (const TPair<FString, int32>& P : SVers) Report += FString::Printf(TEXT(" %s x%d"), *P.Key, P.Value);
				Report += TEXT("\nfailure kinds:\n"); for (const TPair<FString, int32>& P : SFail) Report += FString::Printf(TEXT("  %5d  %s\n"), P.Value, *P.Key);
				for (const FString& F : SFirst) Report += TEXT("  ") + F + TEXT("\n");
			}
		}
		else Report += TEXT("\nSkyrim sample not run (pass -Skyrim=<Skyrim Data folder>)\n");
		return Files.Num() > 0 && Pct >= 99.0;
	}
	static FNvCheck GNifCheck(TEXT("Nif"), &NifCheck);
}
