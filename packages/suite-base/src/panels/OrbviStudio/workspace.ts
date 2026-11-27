// SPDX-License-Identifier: MPL-2.0

import { defaultPlaybackConfig } from "@lichtblick/suite-base/providers/CurrentLayoutProvider/reducers";
import { SaveNewLayout } from "@lichtblick/suite-base/services/LayoutManager/LayoutManager";

export const ORBVI_PANEL_TYPE = "OrbviStudio";
export const ORBVI_WORKSPACE_NAME = "ORBVI STUDIO";
const panelId = `${ORBVI_PANEL_TYPE}!orbvi-workspace`;

export const ORBVI_WORKSPACE: SaveNewLayout = {
  name: ORBVI_WORKSPACE_NAME,
  data: {
    layout: panelId,
    configById: { [panelId]: {} },
    globalVariables: {},
    userNodes: {},
    playbackConfig: { ...defaultPlaybackConfig },
  },
  permission: "CREATOR_WRITE",
};
