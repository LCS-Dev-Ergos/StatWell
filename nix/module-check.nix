{
  pkgs,
  home-manager,
  module,
}:
let
  darwin = pkgs.stdenv.hostPlatform.isDarwin;
  provider = if darwin then "homebrew" else "pacman";
  evaluate =
    enable:
    home-manager.lib.homeManagerConfiguration {
      inherit pkgs;
      modules = [
        module
        {
          home.username = "statwell-test";
          home.homeDirectory = if darwin then "/Users/statwell-test" else "/home/statwell-test";
          home.stateVersion = "24.11";
          services.statwell = {
            inherit enable;
            diskPath = "/tmp/sample disk";
            providers = [ provider ];
            cadences.${provider} = 3600000;
          };
        }
      ];
    };
  enabled = evaluate true;
  disabled = evaluate false;
  hasService =
    config:
    if darwin then config.launchd.agents ? statwell else config.systemd.user.services ? statwell;
in
{
  home-manager =
    assert hasService enabled.config;
    assert builtins.elem enabled.config.services.statwell.package enabled.config.home.packages;
    assert !darwin || enabled.config.launchd.agents.statwell.domain == "gui";
    assert !darwin || enabled.config.launchd.agents.statwell.config.LimitLoadToSessionType == null;
    assert
      !darwin
      || builtins.elem "/tmp/sample disk" enabled.config.launchd.agents.statwell.config.ProgramArguments;
    assert darwin || enabled.config.systemd.user.services.statwell.Service.Restart == "on-failure";
    enabled.activationPackage;
  home-manager-disabled =
    assert !(hasService disabled.config);
    assert !(builtins.elem disabled.config.services.statwell.package disabled.config.home.packages);
    disabled.activationPackage;
}
