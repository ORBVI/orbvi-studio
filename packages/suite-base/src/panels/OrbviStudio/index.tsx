// SPDX-License-Identifier: MPL-2.0

import Panel from "@lichtblick/suite-base/components/Panel";
import { PanelExtensionAdapter } from "@lichtblick/suite-base/components/PanelExtensionAdapter";
import { ORBVI_PANEL_TYPE } from "@lichtblick/suite-base/panels/OrbviStudio/workspace";
import { PanelConfig, SaveConfig } from "@lichtblick/suite-base/types/panels";

import { initOrbviStudioPanel } from "./OrbviStudioPanel";

function OrbviStudioPanelAdapter({
  config,
  saveConfig,
}: {
  config: PanelConfig;
  saveConfig: SaveConfig<PanelConfig>;
}): React.JSX.Element {
  return (
    <PanelExtensionAdapter
      config={config}
      saveConfig={saveConfig}
      initPanel={initOrbviStudioPanel}
    />
  );
}

OrbviStudioPanelAdapter.panelType = ORBVI_PANEL_TYPE;
OrbviStudioPanelAdapter.defaultConfig = {};

export default Panel(OrbviStudioPanelAdapter);
