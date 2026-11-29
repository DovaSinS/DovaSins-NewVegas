using UnrealBuildTool;

public class Nukacola : ModuleRules
{
	public Nukacola(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;   // each .cpp keeps its own anonymous-namespace helpers (FEntry, U32, Sig4...); glued unity files clash on a clean build
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore" });
		PrivateDependencyModuleNames.AddRange(new[] { "Json", "Slate", "SlateCore", "MoviePlayer", "UMG" });   // UMG: FWidgetRenderer draws the Pip-Boy menu into the arm's screen texture   // Slate: game's XML menus; MoviePlayer: synchronous derived intro movies
		PublicDefinitions.Add("NV_MENU_SLATE=1");
		PrivateDependencyModuleNames.AddRange(new[] { "ImageCore", "RHI", "RenderCore", "MeshDescription", "StaticMeshDescription", "SkeletalMeshDescription", "AnimationCore", "PhysicsCore" });
		if (Target.bBuildEditor) PrivateDependencyModuleNames.AddRange(new[] { "UnrealEd", "BlueprintGraph", "AssetRegistry" });
	}
}
