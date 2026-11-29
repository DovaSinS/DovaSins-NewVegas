// Reader for Bethesda .nif models (Skyrim LE bsver 83 + SE bsver 100; Fallout 3 / New Vegas bsver 21..34, NIF 20.2.0.7 user 11). Layout from NifTools nif.xml (read as a manual,
// from the NifTools repo). "DumpRefs" and "v4" in the comments name DovahKin's own check tools, not in this repo. nif.xml is NOT our work: it is the NifTools team's format guide
// (https://github.com/niftools/nifxml); this reader's code is our own. Keeps what drawing needs: shapes with points, normals, UVs, colours, triangles,
// their textures and see-through settings, all moved into the model's own space through the node tree.
#pragma once
#include "CoreMinimal.h"

// A transform in the model's game space: T + X*x + Y*y + Z*z (X, Y, Z = the turned and scaled unit axes).
struct FNifXf
{
	FVector3f T = FVector3f::ZeroVector, X = {1, 0, 0}, Y = {0, 1, 0}, Z = {0, 0, 1};
	FVector3f Dir(const FVector3f& V) const { return X * V.X + Y * V.Y + Z * V.Z; }
	FVector3f Point(const FVector3f& V) const { return T + Dir(V); }
	FNifXf Then(const FNifXf& B) const { FNifXf R; R.T = Point(B.T); R.X = Dir(B.X); R.Y = Dir(B.Y); R.Z = Dir(B.Z); return R; }   // this, then B inside it
};

// A node that moves by itself (NiTransformController, or a looping sequence's NiTransformInterpolator): its parts are
// stored relative to it. Model space at time t: Anim(Parent, t) * Pre * Own(t).
struct FNifAnim
{
	int32 Parent = -1;                      // anim it hangs under (-1 = the model)
	FNifXf Pre;                             // from the parent anim's frame to this node's parent
	FVector3f RestT = FVector3f::ZeroVector; FQuat4f RestQ = FQuat4f::Identity; float RestS = 1;   // pose when a channel has no keys
	TArray<float> QT; TArray<FQuat4f> QV;   // rotation keys (time, quaternion)
	TArray<FVector2f> Eul[3];               // or X / Y / Z rotation keys (time, radians)
	TArray<FVector4f> TK;                   // translation keys (time, x, y, z)
	TArray<FVector2f> SK;                   // scale keys (time, scale)
	float Start = 0, Stop = 0, Freq = 1, Phase = 0; uint32 Cycle = 0;   // timing; Cycle: 0 loop, 1 back and forth, 2 once
	FString Node;
	bool bSeq = false;                     // timing from the model's looping sequence (furniture plays it only when used)
	int32 Billboard = -1;                  // NiBillboardNode: its Billboard Mode (nif.xml BillboardMode); the node turns to face the camera each frame (-1 = not one)
};

// Loop time of a Gamebryo controller (NiTimeController frequency, phase, start, stop, cycle 0 loop / 1 back and forth / 2 once).
float NifLoopTime(float Seconds, float Freq, float Phase, float Start, float Stop, uint32 Cycle);

// An animated shader value (BSLightingShaderPropertyFloat/ColorController, BSEffectShaderPropertyFloat/ColorController,
// BSNiAlphaPropertyTestRefController; nif.xml): keys (time, value xyz) played on the controller's (or looping sequence's) clock.
struct FNifTrack
{
	FString Var;                           // what it drives: EmitMult, EmitColor, Alpha, Gloss, SpecStrength, SpecColor, EnvScale, Refraction, UOffset/VOffset/UScale/VScale,
	                                       // FalloffStart/StopAngle, FalloffStart/StopOpacity, AlphaRef (0..255)
	TArray<FVector4f> Keys;                // (time, x, y, z): float tracks use x
	float Start = 0, Stop = 0, Freq = 1, Phase = 0; uint32 Cycle = 0;
	FVector3f At(float Seconds) const;     // value at that time since the start (linear between keys: the reader keeps no key shapes for these shader tracks: registered in NifFile.cpp as unproven)
};

// Alternate textures of a base form's model (MODS / MO2S / MO3S / MO4S: 3D name, TXST, 3D index). How they are placed: NvResolveSwaps (NvWorldBuild.cpp).
struct FNvSwap { FString Shape; int32 Index = -1; int64 TextureSet = 0; };
struct FNvSwapTex { bool bHide = false; TArray<FString> Tex; };             // the texture set a shape gets (slots as a NIF has them), or hidden (the null texture set)
struct FNvSwapCount { int32 ByIndex = 0, ByName = 0, IndexOnly = 0, Hidden = 0, Missed = 0; };   // placed at the record's shape number with the name matching, by shape name, at the number with a different name, hides its shape, not placed

struct FNifShape
{
	int32 Anim = -1;                       // moving node it hangs under (-1 = still); points are then relative to that node
	int32 GeomIndex = -1;                  // which geometry of the model this is, counted in the game's depth-first walk (TESModelTextureSwap::ApplyTextureSwapToNode 0x0048b130 numbers every NiGeometry it meets)
	FString Name, Shader, Type;            // Shader: block type of the shader property ("" = none); Type: the shape's block type
	TArray<FVector3f> Pos, Normal;         // model space (node transforms applied)
	TArray<FVector3f> Tangent, Binormal;   // the model's own tangent space, moved like Normal; empty = none. src: NiBinaryExtraData "Tangent space (binormal & tangent vectors)" = binormals then tangents (BSShaderManager_CreateTangentSpaceSimple 0x00b54b60 + BuildShaderGeometry 0x00b69be0)
	FNifXf At, Own;                        // At: the transform Pos / Normal were moved by (model space, or the moving node's); Own: the shape's own local transform as read (hair keeps only its own spot: BuildHairFaceGenNodes 0x00655320)
	TArray<FVector2f> UV;
	TArray<FColor> Color;                  // empty = no vertex colours
	TArray<uint32> Index;                  // 3 per triangle
	TArray<FString> Textures;              // lighting shader: texture set slots; effect shader: source, greyscale
	uint32 Flags1 = 0, Flags2 = 0;         // SkyrimShaderPropertyFlags1/2
	uint16 AlphaFlags = 0; uint8 AlphaThreshold = 0; bool bAlpha = false;
	bool bSkinned = false;
	TArray<FString> Up;                    // the node names above it, root first (e.g. a weapon's scabbard parts sit under "Scb")
	TArray<FString> Bones;                 // skinned: bone node names
	TArray<FNifXf> BoneAt;                 // skinned: each bone node's model-space spot in the bind pose (Pos is in that pose)
	TArray<uint16> SkinBone; TArray<float> SkinWeight;   // skinned: 4 per point (strongest bones), weights add to 1
	// Fallout 3 / NV, skin = BSDismemberSkinInstance: its partitions in file order (one per NiSkinPartition partition). On = the game's "Enabled" byte (0 = not drawn),
	// Change = its "State Change" byte, BodyPart = limb number N (N * 1000 = a second piece of limb N, N + 100 = the cap on the cut-off limb, N + 200 = the cap left on the body), Tris = its triangles.
	// Index holds the On partitions only (an unharmed actor: the bytes as the file stores them).   // src: FParser::Dismember (NifFile.cpp)
	struct FPart { uint8 On = 0, Change = 0; uint16 BodyPart = 0; int32 Tris = 0; };
	TArray<FPart> Parts;
	int32 Outside = 0;                     // points outside the part's own stored bounding sphere (should be 0)
	FVector2f UVOffset = {0, 0}, UVScale = {1, 1}, UVSpeed = {0, 0};   // shader UV settings; UVSpeed: scroll per second from its U/V offset controllers
	int32 LightType = -1;                  // lighting shader: its Shader Type (nif.xml BSLightingShaderType: 2 = glow, glow map in texture slot 2)
	FLinearColor Emit = FLinearColor::Black; float EmitMult = 1;   // lighting shader: emissive colour (0..1) and multiple
	// lighting shader, after emissive (nif.xml, SSE): alpha, glossiness (specular power, 0..999), specular colour x strength (0 = none),
	// lighting effect 1 / 2 (soft / rim / back light strengths), and its type's extras: EnvScale (type 1 env map, 11 multilayer),
	// ParallaxPasses / ParallaxScale (type 7), Tint (5 skin / 6 hair tint colour). Texture slots: 3 height, 4 env cube, 5 env mask, 7 back light.
	float MatAlpha = 1, Gloss = 80, SpecStrength = 1, Effect1 = 0.3f, Effect2 = 2, EnvScale = 1, ParallaxPasses = 4, ParallaxScale = 1;
	FLinearColor SpecColor = FLinearColor::White, TypeTint = FLinearColor::White;
	int32 FoShaderType = -1;               // Fallout 3 / NV shader property: its BSShaderType (0 tall grass, 1 default, 2 sky, 3 skin, 4 water, 5 lighting 30, 6 tile, 7 no lighting); Flags1/2 are then BSShaderFlags / BSShaderFlags2; Textures: 0 diffuse, 1 normal, 2 glow, 3 height, 4 env, 5 env mask
	bool bTwoSided = false;                // Fallout 3 / NV: NiStencilProperty draw mode = both sides
	int32 SkyType = -1;                    // sky shader: its sky object type number (nif.xml SkyObjectType)
	float Falloff[4] = {1, 1, 1, 1};       // effect shader: start angle (cos), stop angle (cos), start opacity, stop opacity
	FLinearColor BaseColor = FLinearColor::White; float BaseScale = 1, SoftDepth = 100;   // effect shader base colour x scale (RGB), soft edge depth (game units)
	uint8 LightInfluence = 0;                                                  // effect shader lighting influence (0..255; how much scene light reaches it: unchecked meaning)
	TArray<FNifTrack> Tracks;              // its animated shader / alpha values (that play by themselves: own controller or the looping sequence)
};

// One NiParticleSystem with what its modifiers say (nif.xml NiPSys* blocks). Positions/axes in model space, game units, seconds.
struct FNifParticles
{
	FNifShape Look;                        // shader + alpha settings (no points)
	int32 Anim = -1;                       // moving node the emitter hangs under (-1 = still); At / axes / mesh points relative to it
	FVector3f At = FVector3f::ZeroVector;  // emitter centre (the system's node, model space)
	FVector3f AxisX = {1, 0, 0}, AxisY = {0, 1, 0}, AxisZ = {0, 0, 1};   // emitter turn: particles leave along Z (declination from Z, planar round it)
	FVector3f Box = FVector3f::ZeroVector; // box: width, height, depth; sphere: radius in X; cylinder: radius X, height Z
	FString Emitter;                       // block type of the emitter
	float Speed = 0, SpeedVar = 0, Decl = 0, DeclVar = 0, Planar = 0, PlanarVar = 0;
	FLinearColor Color = FLinearColor::White;
	float Radius = 1, RadiusVar = 0, Life = 1, LifeVar = 0;
	float BirthRate = 0;                   // particles per second (emitter controller)
	int32 Max = 0;                         // most particles alive at once
	FVector3f Gravity = FVector3f::ZeroVector;   // planar gravity: axis x strength (game units / s^2)
	float Drag = 0;                        // drag percentage (0..1 per second)
	float Turbulence = 0;                  // gravity turbulence (random push, game units / s^2)
	float Decay = 0; FVector3f GravityAt = FVector3f::ZeroVector;   // gravity: how it weakens with distance, and where its object is
	float Spin = 0, SpinVar = 0, Angle = 0, AngleVar = 0; bool bRandomSpinSign = false;   // radians / s, radians
	float SubTex[7] = {0, 0, 0, 0, 0, 0, 0}; bool bSubTex = false;   // BSPSysSubTexModifier: start frame, fudge, end frame, loop start, fudge, frame count, fudge
	bool bWorld = true;                    // born into world space
	TArray<FVector3f> EmitPos, EmitNormal; TArray<uint32> EmitTri;   // mesh emitter: its meshes' points, normals, triangles (model space)
	uint32 VelType = 0, EmitFrom = 0; FVector3f EmitAxis = {1, 0, 0};   // nif.xml VelocityType (0 normals, 1 random, 2 axis), EmitFrom (0 points, 1 face centres, 2 edge centres, 3 faces, 4 edges)
	bool bSeq = false;                     // rate / on-off from the model's looping sequence (furniture: only when used)
	TArray<FVector2f> OnKeys;              // emitter on/off over the looping sequence: (time, 1 on / 0 off); empty = always on
	float LoopStart = 0, LoopStop = 0;     // that sequence's time span (s)
	float Fade[6] = {0, 1, 0, 0, 1, 1};    // fade in %, fade out %, colour 1 end %, colour 1 start %, colour 2 end %, colour 2 start %
	FLinearColor Colors[3] = {FLinearColor::White, FLinearColor::White, FLinearColor::White};
	bool bColors = false;                  // has a simple colour modifier
	TArray<float> Scales;                  // size over life (evenly spread)
	TArray<FVector4f> Frames;              // atlas pieces (subtexture offsets)
	// NiPSysSpawnModifier (nif.xml): new particles made from one that dies (NiPSysAgeDeathModifier Spawn on Death) or hits a collider
	struct FSpawn { bool bOn = false; uint16 Gens = 0, MinN = 1, MaxN = 1; float Chance = 1, SpeedVar = 0, DirVar = 0, Life = 0, LifeVar = 0; };
	FSpawn DeathSpawn;
	// NiPSysBombModifier: a push from a point (model space); Decay type 0 none, 1 linear, 2 exponential; Symmetry 0 sphere, 1 cylinder, 2 plane
	struct FBomb { FVector3f At, Axis; float Decay = 0, DeltaV = 0; uint32 DecayType = 0, Symmetry = 0; };
	TArray<FBomb> Bombs;
	// NiPSysPlanarCollider / NiPSysSphericalCollider (under NiPSysColliderManager): model space; plane = At + AxisX * x + AxisY * y, |x| <= Half.X, |y| <= Half.Y
	struct FCollider { bool bPlane = true, bDie = false; float Bounce = 1, Radius = 0; FVector3f At, AxisX, AxisY; FVector2f Half; FSpawn Spawn; };
	TArray<FCollider> Colliders;
	float SphereGravity = 0;               // spherical NiPSysGravityModifier (Force Type 1): pull toward GravityAt (game units / s^2, Decay as read)
	float InheritChance = 0, InheritMult = 0, InheritVar = 0;   // BSPSysInheritVelocityModifier: chance (0..100), x the emitter's own speed, variation
	bool bStrip = false; uint16 StripPoints = 0; float StripCap[2] = {0, 0}, StripDelta = 0;   // BSStripParticleSystem + BSStripPSysData + BSPSysStripUpdateModifier (ribbon trail)
	float Lod[4] = {0, 0, 1, 1};           // BSPSysLODModifier: begin distance, end distance, end emit scale, end size (kept: units unchecked)
};

// A BSValueNode: the game puts the model of the ADDN (addon node) record with this number here. Model space, game units;
// axes carry the node's turn and scale.
struct FNifAddon { uint32 Index = 0; int32 Anim = -1; FVector3f At, AxisX, AxisY, AxisZ; };   // Anim: moving node it hangs under

struct FNif
{
	TArray<FNifAddon> Addons;
	TArray<FNifParticles> Particles;
	bool Parse(const TArray<uint8>& Bytes, FString& Error);
	TArray<FNifAnim> Anims;
	// BSFurnitureMarkerNode (Skyrim SE) position, or Fallout 3 / New Vegas BSFurnitureMarker position (nif.xml FurniturePosition; the game's FurnitureMark: x y z, ushort heading, byte marker number):
	// model space. Skyrim: Heading radians round Z, Type 1 sit, 2 sleep, 4 lean, Entry bits front, behind, right, left, up. Fallout: Number = the marker number 1..40 ("Position Ref 1": which furnituremarkerNN it is),
	// OrientRaw = the stored ushort orientation (its unit is not proven: Heading stays 0), Type = the game's own class of that number: 1 sit (10..20, 26), 2 sleep (under 10), 0 any other number
	// // src: TESFurniture::IsFurnitureSleepMarker 0x005094f0, IsFurnitureSitMarker 0x00509510 (tesfurniture.cpp); FurnitureMark layout include\FurnitureMark.h; nif.xml FurniturePosition (bsver <= 34)
	struct FMarker { FVector3f At = FVector3f::ZeroVector; float Heading = 0; uint16 Type = 0, Entry = 0; uint8 Number = 0; uint16 OrientRaw = 0; bool bFallout = false; };
	TArray<FMarker> Markers;
	FString BehaviorGraph; bool bGraphOnSkeleton = false;   // BSBehaviorGraphExtraData: the model's own behavior .hkx (doors, traps, levers), Controls Base Skeleton
	struct FTextKey { float Time = 0; FString Text; };
	struct FSequence { FString Name; uint32 Cycle = 0; float Freq = 1, Start = 0, Stop = 0; TArray<FTextKey> Keys; };   // every NiControllerSequence with its NiTextKeyExtraData (start / end / sound notes)
	TArray<FSequence> Sequences;
	TArray<FTextKey> NodeKeys;             // NiTextKeyExtraData hung on a node, not a sequence
	FNifXf AnimAt(int32 A, float Seconds) const;   // model-space frame of moving node A at that time since the start
	struct FSeqTrack { FString Seq; int32 Anim = -1; FNifAnim Keys; };   // a played sequence's keys for one moving node (its timing: the sequence's; cycle 2 = once, then held)
	TArray<FSeqTrack> SeqTracks;
	FNifXf AnimAt(int32 A, float Seconds, const FString& Seq) const;   // as above while sequence Seq plays (nodes it does not move: their own keys); "" = AnimAt(A, Seconds)
	bool HasSeq(const FString& Seq) const { for (const FSeqTrack& T : SeqTracks) if (T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) return true; return false; }
	float SeqLength(const FString& Seq) const;     // seconds from start to stop at its frequency (0 = none)
	int32 RestSame = 0, RestTurned = 0;    // check: animation rest pose vs the node's stored turn (same = quaternion maths right)
	TArray<FNifShape> Shapes;
	// NiPointLight / NiAmbientLight blocks: model space, game units; Name = the node it hangs under. Colours as stored (0..1).
	// port: 0x00a68ea0 NiDynamicEffect::LoadBinary full (switch byte, affected node count + ids), 0x00a72080 NiLight::LoadBinary full (dimmer, ambient, diffuse, specular), 0x00a7d840 NiPointLight::LoadBinary full (3 attenuation floats)
	struct FLight { FString Name; bool bPoint = false, bOn = true; FVector3f At = FVector3f::ZeroVector; float Dimmer = 1; FLinearColor Ambient, Diffuse, Specular; FVector3f Atten = FVector3f::ZeroVector; };
	TArray<FLight> Lights;
	FString Prn;                          // root NiStringExtraData "Prn": the body node it hangs on (e.g. WeaponSword)
	// BSBound extra data on a root node (nif.xml BSBound: name, Center, Dimensions): the box the game reads for an actor's character controller shape (model space, game units; Half = half extents).
	// src: bhkCharacterController_InitShapes @fnv 0x00c72410 (BSBound_Find(node): extents * scale, centre * scale)
	struct FBoundBox { bool bValid = false; FVector3f Centre = FVector3f::ZeroVector, Half = FVector3f::ZeroVector; };
	FBoundBox Bound;
	// One primitive of a rigid body's Havok shape (model space, game units): capsule / sphere (A, B, Radius), box (Frame = the body's frame, Half in Havok units: corners = Frame.Point(+-Half)).
	struct FPrim { uint8 Kind = 0; FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector; float Radius = 0; FVector3f Half = FVector3f::ZeroVector; FNifXf Frame; };   // Kind: 0 capsule, 1 sphere, 2 box, 3 cylinder
	TMap<FString, FNifXf> NodeAt;          // every node's model-space spot by name (skeletons)
	TArray<FString> BlockTypes;            // type name per block
	// A node of the model's tree with its LOCAL transform (skeletons, actor animation): set bBones before Parse, read Bones after. Every NiNode kind,
	// hidden or not, root included; parents come before children. Turn = quaternion of the stored rotation matrix (M * column vector).
	struct FBone { FString Name; int32 Parent = -1; FVector3f T = FVector3f::ZeroVector; FQuat4f Q = FQuat4f::Identity; float S = 1; };
	bool bBones = false;
	TArray<FBone> Bones;
	bool bDescribe = false;                // set before Parse: fill Tree (DumpRefs -Show)
	TArray<FString> Tree;                  // one line per block: index, type, name, flags, controller; sequences with their controlled blocks
	uint32 BsVersion = 0;
	bool IsFallout() const { return BsVersion >= 21 && BsVersion <= 34; }   // Fallout 3 / New Vegas stream (properties live in the node's property list, no BSTriShape)
	int32 Hidden = 0;                      // parts skipped because their Hidden flag is set
	bool bKeepHidden = false;              // set before Parse: hidden parts are read too (a menu that un-hides them, LoveTesterMenu); their own names go to CulledNames
	TSet<FString> CulledNames;             // NiAVObject flag 0x1 (APP_CULLED, NiAVObject::SetAppCulled) set in the file, by node / shape name
	bool bGeomUnsure = false;              // a hidden node's children were skipped, so FNifShape::GeomIndex of later shapes may be too low (texture swaps then go by the shape name)
	int32 SkinCopy = 0, SkinMapped = 0;
	int32 PartsOff = 0, PartsUnread = 0;   // dismember partitions left out of FNifShape::Index (stored not enabled) / shapes whose partition list could not be matched to triangles (Index left as the data block has it)
	int32 SkinBones = 0, SkinPlain = 0, SkinNoBone = 0, SkinUnweighted = 0;   // skinned parts placed by bone weights / by their node (no weights) / bones not found / points with no weight    // skin partitions read from Triangles Copy (shared points) / through the vertex map
	TArray<FVector3f> Hit;                 // the game's own Havok collision as triangles (3 points each), model space, game units
	TMap<FString, int32> FxNotes;          // particle parts not read or read wrong (type or reason) -> count
	TMap<FString, int32> HitNotes;         // Havok parts not turned into triangles (type or reason) -> count
	TMap<FString, int32> NotRead;          // gap list: block kinds no reader opened, and node kinds walked as a plain NiNode ("(own fields)") -> blocks (DumpRefs -Models=)
	TMap<int32, int32> HitLayers;          // Havok layer (nif.xml SkyrimLayer) -> bodies; walk-through layers are left out
	struct FBody { float Mass = 0, LinDamp = 0, AngDamp = 0, Gravity = 1, Friction = 0, Restitution = 0; uint8 Motion = 0, Layer = 0, FilterFlags = 0; uint16 Group = 0; int32 Block = -1; FString Node;   // bhkRigidBody info (nif.xml Skyrim layout; motion 1 dynamic .. 7 fixed, keyframed 6); Node: the NiNode it moves
		TArray<TArray<FVector3f>> Hulls; FVector3f At = FVector3f::ZeroVector; TArray<FPrim> Prims; };   // its convex parts (points, model space, game units); At: its frame's origin (model space)
	TArray<FBody> Bodies;                  // one per rigid body read (carts, cabbages: mass > 0, motion dynamic)
	struct FJoint { FString Kind; int32 A = -1, B = -1; FVector3f Pivot, Axis, Twist; float Min = 0, Max = 0, Cone = 0, Friction = 0, Miss = 0, Break = 0; bool bRemoveBroken = false; };   // Break: bhkBreakableConstraint threshold (0 = never breaks; units unchecked), Kind = the wrapped kind   // bhk*Constraint: bodies (index in Bodies), pivot + hinge / twist axis in model space; Miss: pivot A vs B apart (check)
	TArray<FJoint> Joints;
	static constexpr float HavokScaleFo = 6.9991255f;   // Fallout 3 / New Vegas: Havok units -> game units. Game source: blk_00ca0000 DAT_011b1864 (x,y,z * 6.9991255)
	static constexpr float HavokScale = 69.99124f;   // Havok units -> game units (checked: DumpRefs -Models= compares collision and model sizes)
};

// ---------------------------------------------------------------------------------------------------------------------------------------
// Animation files (.kf): NiControllerSequence + controlled blocks (NiTransformInterpolator + NiTransformData, NiBSplineCompTransformInterpolator +
// NiBSplineData + NiBSplineBasisData, NiFloatInterpolator + NiFloatData, NiBoolInterpolator + NiBoolData) + NiTextKeyExtraData. Layout: nif.xml (NifTools),
// evaluation ported from Gamebryo 2.2 (fnv_decomp\src\gamebryo2.2\corelibs\nianimation: nibsplinecomptransforminterpolator, nibsplinedata,
// niposkey, nirotkey). Rotations are Gamebryo quaternions (x y z w as stored by FQuat4f); keys are in the node's LOCAL space (relative to its parent).
// Key types (nif.xml KeyType): 1 linear, 2 quadratic (Hermite, forward / backward tangents), 3 TBC, 4 XYZ rotation, 5 constant.
template <class T> struct TKfKeys
{
	uint8 Type = 0;                        // 0 = no keys
	TArray<float> Time; TArray<T> Val;
	TArray<T> Fwd, Bwd;                    // quadratic keys only
	TArray<FVector3f> Tbc;                 // TBC keys only: tension, bias, continuity
	int32 Num() const { return Time.Num(); }
};
struct FKfTrack
{
	FString Node, Property, CtrlType, CtrlId, InterpId, Interp;   // controlled block strings; Interp = block type of the interpolator
	uint8 Priority = 0;
	FVector3f PoseT = FVector3f::ZeroVector; FQuat4f PoseQ = FQuat4f::Identity; float PoseS = 1;   // interpolator's own value (a channel with no keys uses it; |v| >= 1e30 = invalid: the node's own)
	TKfKeys<FVector3f> Pos; TKfKeys<FQuat4f> Rot; TKfKeys<float> Euler[3]; TKfKeys<float> Scale;   // Euler: Rot.Type == 4 uses these
	TKfKeys<float> Float; float PoseF = 0;                      // NiFloatInterpolator (head tracking, morph weights...); not applied to bones
	TKfKeys<uint8> Bool; uint8 PoseB = 2; bool bBool = false;  // NiBoolInterpolator (+ NiBoolData): a NiVisController's on / off; PoseB 2 = the interpolator's own value is invalid
	bool bSplineF = false;                 // NiBSplineTransformInterpolator: the control points are plain floats (FKfSeq::SplineF), not the compact shorts
	bool bSpline = false; float SStart = 0, SStop = 1; uint32 TH = 0xFFFFFFFF, RH = 0xFFFFFFFF, SH = 0xFFFFFFFF; float Off[6] = {0, 0, 0, 0, 0, 0}; int32 NumCP = 0;   // B-spline: handles (offsets into FKfSeq::Spline), offset + half range per channel, control point count
	bool bTransform = false;               // moves a node (NiTransformInterpolator / NiBSplineCompTransformInterpolator)
	int32 KeyCount() const { return Pos.Num() + Rot.Num() + Euler[0].Num() + Euler[1].Num() + Euler[2].Num() + Scale.Num() + Float.Num(); }
};
struct FKfSeq
{
	FString Name, AccumRoot;               // Name = the animation group name ("Idle", "Forward", "AttackLeft_A"); AccumRoot = "Bip01"
	uint32 Cycle = 0; float Freq = 1, Start = 0, Stop = 0, Weight = 1;   // Cycle: 0 loop, 1 back and forth, 2 once
	TArray<FKfTrack> Tracks;
	TArray<FNif::FTextKey> Keys;           // the text keys ("start", "end", "Blend: 6", "Enum: Left", "Sound: ...", "prn: Bip01 R Hand"...)
	TArray<int16> Spline;                  // NiBSplineData compact control points (shared by the tracks)
	TArray<float> SplineF;                 // NiBSplineData float control points (NiBSplineTransformInterpolator tracks)
	float Length() const { return (Stop - Start) / FMath::Max(Freq, 1e-3f); }
	// Local transform of track I at sequence time T (seconds from Start, already looped by the caller); Mask: 1 translation, 2 rotation, 4 scale = channels this track moves.
	void Sample(int32 I, float T, FVector3f& Pos, FQuat4f& Rot, float& Scale, uint8& Mask) const;
	int32 TextKeyIndex(const TCHAR* Prefix, int32 From = 0) const { for (int32 i = From; i < Keys.Num(); ++i) if (Keys[i].Text.StartsWith(Prefix, ESearchCase::IgnoreCase)) return i; return INDEX_NONE; }
};
struct FKf
{
	TArray<FKfSeq> Seqs;
	uint32 BsVersion = 0;
	TMap<FString, int32> NotRead;          // block types no reader opened -> blocks
	TMap<FString, int32> KeyKinds;         // "pos linear", "rot xyz", "spline" ... -> channels, for the check
	bool bNamesOnly = false;               // set before Parse: read only each sequence's name (building the file set of a skeleton), keys are left out
	bool Parse(const TArray<uint8>& Bytes, FString& Error);
	int64 TotalKeys() const;
};
