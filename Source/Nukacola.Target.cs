using UnrealBuildTool;

public class NukacolaTarget : TargetRules
{
	public NukacolaTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("Nukacola");
	}
}
