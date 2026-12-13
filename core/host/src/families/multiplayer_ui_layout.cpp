#include <openloader/core/multiplayer_ui_layout.h>

#include <string>

namespace openloader::core {

namespace {

std::string BuildRecentRowsJson() {
	std::string out;
	for (int i = 0; i < 5; ++i) {
		const int         y          = 515 + i * 96;
		const std::string idx        = std::to_string(i);
		const std::string upBtn      = i == 0 ? "MpJoinActionBtn" : ("MpRecentBtn" + std::to_string(i - 1));
		const std::string upDel      = i == 0 ? "MpJoinActionBtn" : ("MpRecentDel" + std::to_string(i - 1));
		const std::string downBtnNav = i < 4 ? (R"({ "name": "MpRecentBtn)" + std::to_string(i + 1) + R"(" })")
		                                     : std::string(R"({ "panelBoundary": true })");
		const std::string downDelNav = i < 4 ? (R"({ "name": "MpRecentDel)" + std::to_string(i + 1) + R"(" })")
		                                     : std::string(R"({ "panelBoundary": true })");
		out += R"(,
						{
							"type": "Widget",
							"name": "MpRecentRow)"
		       + idx + R"(",
							"fields": {
								"rect": { "x": 0, "y": )"
		       + std::to_string(y) + R"(, "width": 1730, "height": 84 }
							},
							"children": [
								{
									"type": "ButtonWidget",
									"name": "MpRecentBtn)"
		       + idx + R"(",
									"fields": {
										"rect": { "x": 560, "y": 0, "width": 540, "height": 76 },
										"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
										"hoveredFrame": 3,
										"disabledFrame": 2,
										"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonMed",
										"textString": "",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:RecentSelect)"
		       + idx + R"(",
										"navigation": {
											"up": { "name": ")"
		       + upBtn + R"(" },
											"down": )"
		       + downBtnNav + R"(,
											"left": { "panelBoundary": true },
											"right": { "name": "MpRecentDel)"
		       + idx + R"(" }
										}
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpRecentDel)"
		       + idx + R"(",
									"fields": {
										"rect": { "x": 1120, "y": 4 },
										"filename": "PANEL\\closebtn_4x",
										"hoveredFrame": 3,
										"focusIndicatorFilename": "Controller/HoverImages/CheckBox_Hover",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:RecentDelete)"
		       + idx + R"(",
										"navigation": {
											"up": { "name": ")"
		       + upDel + R"(" },
											"down": )"
		       + downDelNav + R"(,
											"left": { "name": "MpRecentBtn)"
		       + idx + R"(" },
											"right": { "panelBoundary": true }
										}
									}
								}
							]
						})";
	}
	return out;
}

}

std::string BuildOpenLoaderMultiplayerPanelJson(bool controllerMode) {
	const char* backgroundFilename =
		controllerMode ? "Controller/Panel/MainPanelBG_Options" : "\\\\PANEL\\\\Options\\\\FrontEndOptionsBG";
	const char* tabsX = controllerMode ? "156" : "112";

	std::string json = R"json({
	"type": "Modal",
	"name": "OpenLoaderMultiplayerPanel",
	"fields": {
		"priority": 9005,
		"fitToParent": true,
		"isDismissable": false,
		"defaultWidget": "MpHostActionBtn"
	},
	"children": [
		{
			"type": "RectangleWidget",
			"name": "Scrim",
			"fields": {
				"fitToScreen": true,
				"color": [ 0.0, 0.0, 0.0, 0.7 ]
			}
		},
		{
			"type": "ClickCatcherWidget",
			"name": "ClickCatcher",
			"fields": {
				"fitToParent": true
			}
		},
		{
			"type": "Widget",
			"name": "Frame",
			"fields": {
				"anchor": { "x": 0.5, "y": 0.5 },
				"rect": "$SettingsPanelAnchorRect"
			},
			"children": [
				{
					"type": "ImageWidget",
					"name": "Background",
					"fields": {
						"filename": ")json";
	json += backgroundFilename;
	json += R"json("
					}
				},
				{
					"type": "TextBoxWidget",
					"name": "Title",
					"fields": {
						"rect": { "x": 0, "y": 45, "width": 1950, "height": 103 },
						"style": "$StyleTitleBlock",
						"text": "TCP/IP MULTIPLAYER"
					}
				},
				{
					"type": "ButtonWidget",
					"name": "CloseButton",
					"fields": {
						"rect": { "x": 1868, "y": 8 },
						"filename": "PANEL\\closebtn_4x",
						"hoveredFrame": 3,
						"focusIndicatorFilename": "Controller/HoverImages/CheckBox_Hover",
						"sound": "cursor_close_window_hd",
						"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Close",
						"acceptsEscKeyEverywhere": true
					}
				},
				{
					"type": "TabBarWidget",
					"name": "MpModeTabs",
					"fields": {
						"rect": { "x": )json";
	json += tabsX;
	json += R"json(, "y": 155, "width": 574, "height": 121 },
						"tabCount": 2,
						"tabSize": { "x": 286, "y": 121 },
						"tabPadding": { "x": 2, "y": 0 },
						"unavailableTabsLeaveGaps": false,
						"filename": "Controller/Panel/Stash/V2/StashTabs",
						"inactiveFrames": [ 1, 1 ],
						"activeFrames": [ 0, 0 ],
						"disabledFrames": [ 1, 1 ],
						"activeTextColor": "$TabsActiveTextColor",
						"inactiveTextColor": "$TabsInactiveTextColor",
						"disabledTextColor": "$FontColorGray",
						"focusIndicatorFilename": "Controller/HoverImages/StashTab_Hover",
						"tabTextOffset": { "x": 0, "y": -4 },
						"textStyle": {
							"options": { "lineWrap": true },
							"pointSize": "$SmallFontSize",
							"alignment": { "h": "center", "v": "center" },
							"fontColor": "$FontColorWhite",
							"spacing": { "leading": 0.9, "kerning": 0.90 }
						},
						"textStrings": [ "HOST GAME", "JOIN GAME" ],
						"tabMessages": [
							"PanelManager:OpenPanel:OLMultiplayer:TabHost",
							"PanelManager:OpenPanel:OLMultiplayer:TabJoin"
						],
						"enableControllerTabSwitching": true,
						"automaticallyPositionIndicators": true
					}
				},
				{
					"type": "TextBoxWidget",
					"name": "CharSummary",
					"fields": {
						"rect": { "x": 790, "y": 185, "width": 1050, "height": 64 },
						"style": {
							"fontColor": "$FontColorLightGold",
							"pointSize": "$MediumFontSize",
							"alignment": { "h": "right", "v": "center" }
						},
						"text": ""
					}
				},
				{
					"type": "Widget",
					"name": "HostTabContent",
					"fields": {
						"rect": { "x": 110, "y": 310, "width": 1730, "height": 1220 }
					},
					"children": [
						{
							"type": "TextBoxWidget",
							"name": "HostSectionTitle",
							"fields": {
								"rect": { "x": 0, "y": 0, "width": 1730, "height": 64 },
								"style": "$StyleSettingsTitle",
								"text": "HOST GAME"
							},
							"children": [
								{
									"type": "ImageWidget",
									"name": "HostDivider",
									"fields": {
										"rect": "$OptionsDividerRect",
										"filename": "PauseMenu\\Divider"
									}
								}
							]
						},
						{
							"type": "TextBoxWidget",
							"name": "MpDiffLabel",
							"fields": {
								"rect": { "x": 0, "y": 135, "width": 900, "height": 72 },
								"style": "$StyleSettingsText",
								"text": "Difficulty"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpDiffLeft",
							"fields": {
								"rect": { "x": 1030, "y": 149 },
								"filename": "PauseMenu\\LeftArrow",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"focusIndicatorFilename": "Controller/HoverImages/SmallArrowL_Hover",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:DiffDec",
								"navigation": {
									"up": { "panelBoundary": true },
									"down": { "name": "MpPortDecBtn" },
									"left": { "panelBoundary": true },
									"right": { "name": "MpDiffRight" }
								}
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpDiffValue",
							"fields": {
								"rect": { "x": 1102, "y": 135, "width": 452, "height": 72 },
								"style": "$StyleSettingsCarousel",
								"text": "Normal"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpDiffRight",
							"fields": {
								"rect": { "x": 1566, "y": 149 },
								"filename": "PauseMenu\\RightArrow",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"focusIndicatorFilename": "Controller/HoverImages/SmallArrowR_Hover",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:DiffInc",
								"navigation": {
									"up": { "panelBoundary": true },
									"down": { "name": "MpPortIncBtn" },
									"left": { "name": "MpDiffLeft" },
									"right": { "panelBoundary": true }
								}
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpDiffHint",
							"fields": {
								"rect": { "x": 0, "y": 215, "width": 1730, "height": 48 },
								"style": "$StyleSettingsText",
								"text": ""
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpPortLabel",
							"fields": {
								"rect": { "x": 0, "y": 320, "width": 860, "height": 72 },
								"style": "$StyleSettingsText",
								"text": "Port (1024-65535)"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpPortDecBtn",
							"fields": {
								"rect": { "x": 948, "y": 334 },
								"filename": "PauseMenu\\LeftArrow",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"repeatDelayMS": 100,
								"focusIndicatorFilename": "Controller/HoverImages/SmallArrowL_Hover",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:PortDec",
								"navigation": {
									"up": { "name": "MpDiffLeft" },
									"down": { "name": "MpCopyLanBtn" },
									"left": { "panelBoundary": true },
									"right": { "name": "MpPortFocusBtn" }
								}
							}
						},
						{
							"type": "ImageWidget",
							"name": "MpPortBg",
							"fields": {
								"rect": { "x": 1018, "y": 291, "width": 612, "height": 131 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpPortFocusBtn",
							"fields": {
								"rect": { "x": 1018, "y": 291, "width": 612, "height": 131 },
								"focusIndicatorFilename": "Controller/HoverImages/JoinGameInput_Hover",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusPort",
								"navigation": {
									"up": { "name": "MpDiffLeft" },
									"down": { "name": "MpCopyLanBtn" },
									"left": { "name": "MpPortDecBtn" },
									"right": { "name": "MpPortIncBtn" }
								}
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpPortText",
							"fields": {
								"rect": { "x": 1038, "y": 324, "width": 572, "height": 64 },
								"style": "$StyleSettingsNumeric",
								"text": "4000"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpPortIncBtn",
							"fields": {
								"rect": { "x": 1646, "y": 334 },
								"filename": "PauseMenu\\RightArrow",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"repeatDelayMS": 100,
								"focusIndicatorFilename": "Controller/HoverImages/SmallArrowR_Hover",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:PortInc",
								"navigation": {
									"up": { "name": "MpDiffRight" },
									"down": { "name": "MpCopyLanBtn" },
									"left": { "name": "MpPortFocusBtn" },
									"right": { "panelBoundary": true }
								}
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpLanLabel",
							"fields": {
								"rect": { "x": 0, "y": 460, "width": 900, "height": 72 },
								"style": "$StyleSettingsText",
								"text": "Your LAN Address"
							}
						},
						{
							"type": "ImageWidget",
							"name": "MpLanBg",
							"fields": {
								"rect": { "x": 1040, "y": 446, "width": 568, "height": 85 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_AddressBox"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpLanAddressText",
							"fields": {
								"rect": { "x": 1054, "y": 456, "width": 540, "height": 64 },
								"style": "$StyleSettingsNumeric",
								"text": "127.0.0.1:4000"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpCopyLanBtn",
							"fields": {
								"rect": { "x": 1101, "y": 580 },
								"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonMed",
								"textString": "COPY",
								"text/style": "$StyleFEButtonText",
								"textColor": "$LightButtonTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:CopyLan",
								"navigation": {
									"up": { "name": "MpPortFocusBtn" },
									"down": { "name": "MpHostActionBtn" },
									"left": { "panelBoundary": true },
									"right": { "panelBoundary": true }
								}
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpHostHint",
							"fields": {
								"rect": { "x": 0, "y": 760, "width": 1730, "height": 64 },
								"style": "$StyleSettingsText",
								"text": ""
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpHostActionBtn",
							"fields": {
								"rect": { "x": 631, "y": 900 },
								"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
								"hoveredFrame": 3,
								"disabledFrame": 2,
								"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonMed",
								"textString": "HOST GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$LightButtonTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Host",
								"navigation": {
									"up": { "name": "MpCopyLanBtn" },
									"down": { "panelBoundary": true },
									"left": { "panelBoundary": true },
									"right": { "panelBoundary": true }
								}
							}
						}
					]
				},
				{
					"type": "Widget",
					"name": "JoinTabContent",
					"fields": {
						"rect": { "x": 110, "y": 310, "width": 1730, "height": 1220 }
					},
					"children": [
						{
							"type": "TextBoxWidget",
							"name": "JoinSectionTitle",
							"fields": {
								"rect": { "x": 0, "y": 0, "width": 1730, "height": 64 },
								"style": "$StyleSettingsTitle",
								"text": "JOIN GAME"
							},
							"children": [
								{
									"type": "ImageWidget",
									"name": "JoinDivider",
									"fields": {
										"rect": "$OptionsDividerRect",
										"filename": "PauseMenu\\Divider"
									}
								}
							]
						},
						{
							"type": "Widget",
							"name": "JoinIdleContent",
							"fields": {
								"rect": { "x": 0, "y": 110, "width": 1730, "height": 1110 }
							},
							"children": [
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpLabel",
									"fields": {
										"rect": { "x": 0, "y": 30, "width": 700, "height": 72 },
										"style": "$StyleSettingsText",
										"text": "Server Address (IP or IP:Port)"
									}
								},
								{
									"type": "ImageWidget",
									"name": "MpJoinIpBg",
									"fields": {
										"rect": { "x": 720, "y": 11, "width": 610, "height": 110 },
										"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpJoinIpFocusBtn",
									"fields": {
										"rect": { "x": 720, "y": 11, "width": 610, "height": 110 },
										"focusIndicatorFilename": "Controller/HoverImages/JoinGameInput_Hover",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusJoinIp",
										"navigation": {
											"up": { "panelBoundary": true },
											"down": { "name": "MpJoinActionBtn" },
											"left": { "panelBoundary": true },
											"right": { "name": "MpPasteIpBtn" }
										}
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpText",
									"fields": {
										"rect": { "x": 740, "y": 34, "width": 570, "height": 64 },
										"style": "$StyleSettingsNumeric",
										"text": "127.0.0.1:4000"
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpPasteIpBtn",
									"fields": {
										"rect": { "x": 1356, "y": 20 },
										"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonSmall",
										"hoveredFrame": 3,
										"disabledFrame": 2,
										"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonSmall_Hover",
										"textString": "PASTE",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:PasteJoinIp",
										"navigation": {
											"up": { "panelBoundary": true },
											"down": { "name": "MpJoinActionBtn" },
											"left": { "name": "MpJoinIpFocusBtn" },
											"right": { "panelBoundary": true }
										}
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpJoinHint",
									"fields": {
										"rect": { "x": 0, "y": 145, "width": 1730, "height": 56 },
										"style": "$StyleSettingsText",
										"text": ""
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpJoinActionBtn",
									"fields": {
										"rect": { "x": 631, "y": 225 },
										"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
										"hoveredFrame": 3,
										"disabledFrame": 2,
										"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonMed",
										"textString": "JOIN GAME",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Join",
										"navigation": {
											"up": { "name": "MpJoinIpFocusBtn" },
											"down": { "name": "MpRecentBtn0" },
											"left": { "panelBoundary": true },
											"right": { "panelBoundary": true }
										}
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "RecentSectionTitle",
									"fields": {
										"rect": { "x": 0, "y": 395, "width": 1730, "height": 64 },
										"style": "$StyleSettingsTitle",
										"text": "RECENT SERVERS"
									},
									"children": [
										{
											"type": "ImageWidget",
											"name": "RecentDivider",
											"fields": {
												"rect": "$OptionsDividerRect",
												"filename": "PauseMenu\\Divider"
											}
										}
									]
								},
								{
									"type": "TextBoxWidget",
									"name": "MpRecentEmpty",
									"fields": {
										"rect": { "x": 0, "y": 520, "width": 1730, "height": 56 },
										"style": "$StyleSettingsText",
										"text": "No recent servers"
									}
								})json";
	json += BuildRecentRowsJson();
	json += R"json(
							]
						},
						{
							"type": "Widget",
							"name": "JoinConnectingContent",
							"fields": {
								"rect": { "x": 0, "y": 110, "width": 1730, "height": 1110 }
							},
							"children": [
								{
									"type": "TextBoxWidget",
									"name": "MpConnectingText",
									"fields": {
										"rect": { "x": 0, "y": 240, "width": 1730, "height": 120 },
										"style": "$StyleSettingsTitle",
										"text": "Connecting..."
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpCancelConnectBtn",
									"fields": {
										"rect": { "x": 631, "y": 440 },
										"filename": "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
										"hoveredFrame": 3,
										"disabledFrame": 2,
										"focusIndicatorFilename": "Controller/HoverImages/FrontEndButtonMed",
										"textString": "CANCEL",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:CancelConnect",
										"navigation": {
											"up": { "panelBoundary": true },
											"down": { "panelBoundary": true },
											"left": { "panelBoundary": true },
											"right": { "panelBoundary": true }
										}
									}
								}
							]
						}
					]
				},
				{
					"type": "TextBoxWidget",
					"name": "MpStatusBanner",
					"fields": {
						"rect": { "x": 110, "y": 1550, "width": 1730, "height": 72 },
						"style": {
							"fontColor": "$FontColorLightGold",
							"pointSize": "$MediumFontSize",
							"spacing": "$ReducedSpacing",
							"alignment": { "h": "center", "v": "center" },
							"options": { "lineWrap": true }
						},
						"text": ""
					}
				})json";
	if (controllerMode) {
		json += R"json(,
				{
					"type": "ButtonLegendWidget",
					"name": "Legend",
					"fields": {
						"rect": { "x": 0, "y": 1661, "width": 1950, "height": 103 },
						"text": { "style": "$StyleButtonLegend" },
						"presets": [
							{
								"action": "select",
								"description": "@ControllerPromptSelectCharacter"
							},
							{
								"action": "back",
								"description": "@Return"
							}
						]
					}
				})json";
	}
	json += R"json(
			]
		}
	]
})json";
	return json;
}

}
