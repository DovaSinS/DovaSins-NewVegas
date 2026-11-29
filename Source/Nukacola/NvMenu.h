#pragma once
// New Vegas menu system: the game's own XML "tile" UI (HUD, Pip-Boy, dialogue, barter, terminals, start menu...).
// Ported from the decompile's src/bsmenu (tile.cpp, tile_ob1_variant*.cpp, menu.cpp): the XML loader, the trait/entity
// tables registered by Tile_LoadTextTable (0x009ff970), the expression engine (Tile::Value::SetFloat 0x00a09410) and the
// reference resolver (Tile_GetTileByName 0x00a08b20). Painting lives in NvMenuDraw.cpp (SNvMenu).
// Depends only on NewVegasReader.h and UE. Native menu coordinates (a 960-high virtual screen), never UE units.
#include "CoreMinimal.h"
// Slate painting needs the "Slate" and "SlateCore" modules and NV_MENU_SLATE=1; Nukacola.Build.cs sets both.
// The 0 below is only the fallback when the define is missing.
#ifndef NV_MENU_SLATE
#define NV_MENU_SLATE 0
#endif
#if NV_MENU_SLATE
#include "Widgets/SLeafWidget.h"
#endif

class UNvGameReader;
struct FNvTile;
struct FNvValue;

// Numeric IDs, all taken from Tile_LoadTextTable (tile.cpp) and tile_types / Tile.h in the decompile.
namespace NvT
{
    enum ETileType : int32 { Rect=901, Image=902, Text=903, Nif=904, Menu=905, HotRect=906, Window=907, Radial=908, Template=999 };
    enum EOp : int32 { Copy=2000, Add, Sub, Mul, Div, Min, Max, Mod, Floor, Ceil, Abs, Round, Gt, Gte, Eq, Neq, Lt, Lte, And, Or, Not, OnlyIf, OnlyIfNot, Ref, LParen, RParen };
    enum ERef : int32 { Parent=5001, Me=5002, Sibling=5004, Child=5005, Screen=5006, Globals=5007, Io=5008, GrandParent=5009 };
    enum EToken : int32 { TokValue=3001, TokName=3002, TokSrc=3003, TokTrait=3004 };
    enum ETrait : int32
    {
        X=4001, Y=4002, Visible=4003, Class=4004, ClipWindow=4006, StackingType=4007, Locus=4008, Alpha=4009, Id=4010,
        DisableFade=4011, ListIndex=4012, Depth=4013, Clips=4014, Target=4015, Height=4016, Width=4017, Red=4018,
        Green=4019, Blue=4020, TileFlag=4021, ChildCount=4022, Justify=4023, Zoom=4024, Font=4025, WrapWidth=4026,
        WrapLimit=4027, WrapLines=4028, PageNum=4029, IsHtml=4030, CropY=4031, CropX=4032, MenuFade=4033,
        ExploreFade=4034, MouseOver=4035, String=4036, ShiftClicked=4037, Clicked=4039, ClickSound=4043, FileName=4044,
        FileWidth=4045, FileHeight=4046, RepeatVertical=4047, RepeatHorizontal=4048, Animation=4050, LineCount=4052,
        PageCount=4053, XDefault=4054, XUp=4055, XDown=4056, XLeft=4057, XRight=4058, XButtonA=4061, XButtonB=4062,
        XButtonX=4063, XButtonY=4064, XButtonLT=4065, XButtonRT=4066, XButtonLB=4067, XButtonRB=4068, XButtonStart=4071,
        MouseOverSound=4072, Draggable=4073, DragStartX=4074, DragStartY=4075, DragOffsetX=4076, DragOffsetY=4077,
        DragDeltaX=4078, DragDeltaY=4079, DragX=4080, DragY=4081, Wheelable=4082, WheelMoved=4083, SystemColor=4084,
        Brightness=4085, LineGap=4087, ResolutionConverter=4088, TexAtlas=4089, RotateAngle=4090, RotateAxisX=4091,
        RotateAxisY=4092, User0=4100, User16=4116
    };
    constexpr int32 UserTraitBase = 10000;   // names starting with '_' get IDs from here (Tile_AddUserTrait 0x00a00940)
    constexpr float Unset = -2147483648.0f;  // the "no numeric value" sentinel the parser uses (0x80000000)
}

// One step of a trait's expression: operator + either a literal number or a reference to another tile's value.
struct FNvAction
{
    int32 Op = 0;
    float Literal = 0.f;
    FNvValue* Ref = nullptr;     // resolved reference (null for a literal)
    FString RefName;             // trait name when the trait is an indexed base such as "_filename_"
    int32 RefTrait = 0;
    FNvTile* RefTile = nullptr;
    bool bHasRef = false;
};

// Tile::Value. Number and optional string (a trait is either, or both after a text copy).
struct FNvValue
{
    int32 Trait = 0;
    FNvTile* Tile = nullptr;
    float Num = 0.f;
    FString Text;
    bool bHasText = false;
    TArray<FNvAction> Actions;
    TArray<FNvValue*> Dependents;   // values that read this one (the game's reaction list, DAT_011f3358)
    int32 Depth = 0;                // recursion guard for the dependency update
};

// A parsed XML element (not strict XML). Kept so templates can be built again later.
struct FNvElem
{
    FString Tag;
    TArray<TPair<FString, FString>> Attrs;
    FString Text;                  // trimmed text content, if any
    TArray<TSharedPtr<FNvElem>> Kids;
    int32 Line = 0;
    FNvTile* Tile = nullptr;       // set while a tile tree is built from this element
};

struct FNvTile
{
    int32 Type = 0;
    FString Name;
    FNvTile* Parent = nullptr;
    TArray<FNvTile*> Children;
    TArray<TUniquePtr<FNvValue>> Values;       // creation order (the game evaluates in this order)
    TMap<int32, int32> ValueIndex;             // trait -> Values index
    TMap<FString, TSharedPtr<FNvElem>> Templates;
    bool bBuilding = false;                    // flag 0x10000: expressions wait until the tile is finished
    FString SourceFile;

    FNvValue* Find(int32 Trait) const;
    FNvValue* FindOrAdd(int32 Trait);
    float GetFloat(int32 Trait, float Default = 0.f) const;
    FString GetString(int32 Trait) const;
    FNvTile* FindChildByName(const FString& NameToFind) const;   // Tile_GetChildByName 0x00a03da0 (deep)
    FNvTile* MenuTile();                                          // Tile_GetMenuTile 0x00a03d40
    // port: 0x00a013d0 Tile GetTotalFloat full / 0x00a01440 GetAccumulatedFloat full: the screen x / y = own x / y + every parent's that has locus
    //   (RenderTile::Tile_UpdateTile 0x00a04640 draws the same: a locus tile moves its node, a plain one only its own shapes). Up to and with Stop's parents when Stop is set.
    FVector2f ScreenPos(const FNvTile* Stop = nullptr) const;
    // the base a child adds its own x / y to: this tile's screen position if it has locus (or is a root), else the base it got (Tile_UpdateTile 0x00a04640)
    FVector2f ChildBase(const FVector2f& MyBase) const;
    // The top visible click target under a point (menu coordinates), drawn last wins; positions as ScreenPos. bNeedId: only tiles with an id;
    //   ClipTile: its rows outside it don't count (a list box's clipwindow).
    FNvTile* HitTest(const FVector2f& Pt, bool bNeedId, const FNvTile* ClipTile = nullptr, const FVector2f& Base = FVector2f::ZeroVector);
};

// Counters the loader fills per file (the check prints them).
struct FNvMenuStats
{
    int32 Tiles = 0, Traits = 0, Templates = 0, Includes = 0, SettingStrings = 0;
    int32 UnknownTags = 0, UnknownOps = 0, UnknownEntities = 0, MissingIncludes = 0, ReactionCapHits = 0;
    TMap<FString, int32> UnknownTagNames, UnknownEntityNames;
    TArray<FString> Unresolved;      // "tile.trait src=..."
    int32 UnresolvedCount = 0;
    TMap<int32, int32> OpsRun;       // operator -> times evaluated
};

// Trait / entity / tile-type names as the game registers them.
namespace NvMenuTable
{
    int32 TextToTrait(const FString& Name);       // Tile_TextToTrait 0x00a01860; returns Unset-as-int (INT32_MIN) if unknown
    int32 AddUserTrait(const FString& Name);      // Tile_AddUserTrait 0x00a00940
    FString TraitToText(int32 Trait);
    bool IsIndexedBase(int32 Trait);              // user trait whose name ends with '_', e.g. "_filename_"
}

// One loaded set of menus: the Screen ("MenuRoot") tile, the globals tile and every menu tile tree.
class FNvMenuSystem
{
public:
    FNvMenuSystem();
    ~FNvMenuSystem();
    // Reads the file (and its <include>s, found by file name inside menus/), builds and evaluates the tile tree.
    // Returns the root tiles of the file (also parented under Screen unless it is globals.xml).
    TArray<FNvTile*> LoadFile(UNvGameReader& Reader, const FString& RelativePath, FNvMenuStats& Stats, FString& Error);
    FNvTile* InstantiateTemplate(FNvTile* Parent, const FString& TemplateName, const FString& NewName, FNvMenuStats& Stats);
    void SetScreenSize(float PixelWidth, float PixelHeight);     // menu coordinates are a 960-high virtual screen
    FNvTile* Screen() const { return ScreenTile; }
    FNvTile* Globals() const { return GlobalsTile; }
    FNvTile* FindMenu(const FString& MenuName) const;
    // Menu-to-code seam: set a number/string on a tile by trait name and run the dependency update.
    bool SetNumber(FNvTile* Tile, const FString& Trait, float V, FNvMenuStats* Stats = nullptr);
    bool SetString(FNvTile* Tile, const FString& Trait, const FString& V, FNvMenuStats* Stats = nullptr);
    // Fires after any value changes (the game's per-trait handler list, NotifyHandlersByKey 0x00a0a220).
    TFunction<void(FNvTile&, int32 /*Trait*/)> OnTraitChanged;
    // A list box (list_box.xml) after its rows changed: VLList::AccumulateTileHeight 0x007269d0 + ScrollList::UpdateScrollTraits 0x007a6920. Returns the rows' total height.
    float LayoutList(FNvTile* List, const TArray<FNvTile*>& Rows, FNvMenuStats& Stats);
    // One page step per wheel notch on the list's scrollbar (the two writes TraitMenu::HandleKey 0x007e73f0 makes: _current_value, _SetInCode 1).
    void WheelList(FNvTile* List, float Notches, FNvMenuStats& Stats);

    // Engine internals the .cpp uses
    void Eval(FNvValue& V, bool bUpdate, FNvMenuStats* Stats);
    void SetFloat(FNvValue& V, float F, bool bClearActions, FNvMenuStats* Stats);
    void SetText(FNvValue& V, const FString& S, bool bClearActions, FNvMenuStats* Stats);
    FNvTile* ResolveRef(FNvTile* From, const FString& Path);
    FNvTile* NewTile(int32 Type, const FString& Name, FNvTile* Parent);
private:
    friend struct FNvLoader;
    TArray<TUniquePtr<FNvTile>> All;
    FNvTile* ScreenTile = nullptr;
    FNvTile* GlobalsTile = nullptr;
    TMap<FString, TSharedPtr<FNvElem>> RootTemplates;
    float ScreenW = 1280.f, ScreenH = 720.f;
};

// The menu-to-code seam: one row per menu class (src/fallout/interface/menus/*), see NvMenu.cpp.
struct FNvMenuClass
{
    int32 MenuId;               // the &XxxMenu; entity value (1001...), -1 if the game never registers one
    const TCHAR* Name;
    const TCHAR* Xml;           // menus/... path ("" when no XML of its own)
    const TCHAR* TileNames;     // comma list: tile names the class code addresses (string literals found in its .cpp)
    const TCHAR* TraitNames;    // comma list: _user / named traits resolved by name in its .cpp
    const TCHAR* TraitIds;      // comma list: numeric trait IDs (4001..4116) its .cpp reads or writes
    int32 SourceFiles;          // decompile files that make the class
};
namespace NvMenuTable { TConstArrayView<FNvMenuClass> Classes(); }

#if NV_MENU_SLATE
// Slate widget: paints a loaded tile tree in OnPaint. Texture loading is a callback (DDS decode is another job).
class SNvMenu : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNvMenu) {}
    SLATE_END_ARGS()
    void Construct(const FArguments&) {}
    // Root: the tile to paint (a menu tile). System supplies the virtual screen height.
    void SetRoot(FNvMenuSystem* InSystem, FNvTile* InRoot) { System = InSystem; Root = InRoot; }
    // Returns a brush for a texture path such as "Interface\\Shared\\x.dds", or null (then a flat colour is drawn).
    TFunction<const FSlateBrush*(const FString& Path)> TextureProvider;
    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geo, const FSlateRect& Clip, FSlateWindowElementList& Out,
        int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const override;
    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1280.0, 960.0); }
private:
    FNvMenuSystem* System = nullptr;
    FNvTile* Root = nullptr;
};
#endif
