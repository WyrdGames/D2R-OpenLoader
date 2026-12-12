#include <openloader/core/multiplayer_ui_layout.h>

#include <string>

namespace openloader::core {

namespace {

std::string BuildRecentRowsJson() {
	std::string out;
	for (int i = 0; i < 5; ++i) {
		const int         y   = 515 + i * 96;
		const std::string idx = std::to_string(i);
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
										"textString": "",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:RecentSelect)"
		       + idx + R"("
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
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:RecentDelete)"
		       + idx + R"("
									}
								}
							]
						})";
	}
	return out;
}

}

std::string BuildOpenLoaderMultiplayerPanelJson() {
	std::string json = R"json({
	"type": "Panel",
	"name": "OpenLoaderMultiplayerPanel",
	"fields": {
		"priority": 9005,
		"fitToParent": true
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
						"filename": "\\PANEL\\Options\\FrontEndOptionsBG"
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
						"sound": "cursor_close_window_hd",
						"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Close",
						"acceptsEscKeyEverywhere": true
					}
				},
				{
					"type": "Widget",
					"name": "ModeTabs",
					"fields": {
						"rect": { "x": 110, "y": 155, "width": 1730, "height": 121 }
					},
					"children": [
						{
							"type": "ButtonWidget",
							"name": "MpTabHostActive",
							"fields": {
								"rect": { "x": 2, "y": 0, "width": 286, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 0,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "HOST GAME",
								"textColor": "$TabsActiveTextColor",
								"sound": "cursor_menu_select_hd",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabHost",
								"text/style": {
									"options": { "lineWrap": true },
									"pointSize": "$SmallFontSize",
									"alignment": { "h": "center", "v": "center" },
									"spacing": { "leading": 0.9, "kerning": 0.90 }
								}
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabHostInactive",
							"fields": {
								"rect": { "x": 2, "y": 0, "width": 286, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 1,
								"hoveredFrame": 1,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "HOST GAME",
								"textColor": "$TabsInactiveTextColor",
								"sound": "cursor_menu_select_hd",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabHost",
								"text/style": {
									"options": { "lineWrap": true },
									"pointSize": "$SmallFontSize",
									"alignment": { "h": "center", "v": "center" },
									"spacing": { "leading": 0.9, "kerning": 0.90 }
								}
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabJoinActive",
							"fields": {
								"rect": { "x": 290, "y": 0, "width": 286, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 0,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "JOIN GAME",
								"textColor": "$TabsActiveTextColor",
								"sound": "cursor_menu_select_hd",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabJoin",
								"text/style": {
									"options": { "lineWrap": true },
									"pointSize": "$SmallFontSize",
									"alignment": { "h": "center", "v": "center" },
									"spacing": { "leading": 0.9, "kerning": 0.90 }
								}
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabJoinInactive",
							"fields": {
								"rect": { "x": 290, "y": 0, "width": 286, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 1,
								"hoveredFrame": 1,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "JOIN GAME",
								"textColor": "$TabsInactiveTextColor",
								"sound": "cursor_menu_select_hd",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabJoin",
								"text/style": {
									"options": { "lineWrap": true },
									"pointSize": "$SmallFontSize",
									"alignment": { "h": "center", "v": "center" },
									"spacing": { "leading": 0.9, "kerning": 0.90 }
								}
							}
						}
					]
				},
				{
					"type": "TextBoxWidget",
					"name": "CharSummary",
					"fields": {
						"rect": { "x": 740, "y": 185, "width": 1090, "height": 64 },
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
						"rect": { "x": 110, "y": 310, "width": 1730, "height": 1240 }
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
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:DiffDec"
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
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:DiffInc"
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
								"rect": { "x": 0, "y": 310, "width": 900, "height": 72 },
								"style": "$StyleSettingsText",
								"text": "Port (1024-65535)"
							}
						},
						{
							"type": "ImageWidget",
							"name": "MpPortBg",
							"fields": {
								"rect": { "x": 1030, "y": 291, "width": 610, "height": 110 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpPortFocusBtn",
							"fields": {
								"rect": { "x": 1030, "y": 291, "width": 610, "height": 110 },
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusPort"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpPortText",
							"fields": {
								"rect": { "x": 1050, "y": 314, "width": 570, "height": 64 },
								"style": "$StyleSettingsNumeric",
								"text": "4000"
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
								"rect": { "x": 1030, "y": 446, "width": 610, "height": 100 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_AddressBox"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpLanAddressText",
							"fields": {
								"rect": { "x": 1050, "y": 464, "width": 570, "height": 64 },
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
								"textString": "COPY",
								"text/style": "$StyleFEButtonText",
								"textColor": "$LightButtonTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:CopyLan"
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
								"textString": "HOST GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$LightButtonTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Host"
							}
						}
					]
				},
				{
					"type": "Widget",
					"name": "JoinTabContent",
					"fields": {
						"rect": { "x": 110, "y": 310, "width": 1730, "height": 1240 }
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
								"rect": { "x": 0, "y": 110, "width": 1730, "height": 1130 }
							},
							"children": [
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpLabel",
									"fields": {
										"rect": { "x": 0, "y": 30, "width": 900, "height": 72 },
										"style": "$StyleSettingsText",
										"text": "Server Address (IP or IP:Port)"
									}
								},
								{
									"type": "ImageWidget",
									"name": "MpJoinIpBg",
									"fields": {
										"rect": { "x": 1030, "y": 11, "width": 610, "height": 110 },
										"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpJoinIpFocusBtn",
									"fields": {
										"rect": { "x": 1030, "y": 11, "width": 610, "height": 110 },
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusJoinIp"
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpText",
									"fields": {
										"rect": { "x": 1050, "y": 34, "width": 570, "height": 64 },
										"style": "$StyleSettingsNumeric",
										"text": "127.0.0.1:4000"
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
										"textString": "JOIN GAME",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Join"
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
								"rect": { "x": 0, "y": 110, "width": 1730, "height": 1130 }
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
										"textString": "CANCEL",
										"text/style": "$StyleFEButtonText",
										"textColor": "$LightButtonTextColor",
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:CancelConnect"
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
						"rect": { "x": 110, "y": 1590, "width": 1730, "height": 72 },
						"style": {
							"fontColor": "$FontColorLightGold",
							"pointSize": "$MediumFontSize",
							"spacing": "$ReducedSpacing",
							"alignment": { "h": "center", "v": "center" },
							"options": { "lineWrap": true }
						},
						"text": ""
					}
				}
			]
		}
	]
})json";
	return json;
}

}
