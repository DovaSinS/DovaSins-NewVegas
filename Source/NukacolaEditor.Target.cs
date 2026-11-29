using UnrealBuildTool;

public class NukacolaEditorTarget : TargetRules
{
	public NukacolaEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("Nukacola");
	}
}
