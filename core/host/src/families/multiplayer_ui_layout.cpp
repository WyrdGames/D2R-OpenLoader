#include <openloader/core/multiplayer_ui_layout.h>

#include <string>

namespace openloader::core {

namespace {

std::string BuildRecentRowsJson() {
	std::string out;
	for (int i = 0; i < 5; ++i) {
		const int         y   = 440 + i * 86;
		const std::string idx = std::to_string(i);
		out += R"(,
						{
							"type": "Widget",
							"name": "MpRecentRow)"
		       + idx + R"(",
							"fields": {
								"rect": { "x": 0, "y": )"
		       + std::to_string(y) + R"(, "width": 980, "height": 80 }
							},
							"children": [
								{
									"type": "ButtonWidget",
									"name": "MpRecentBtn)"
		       + idx + R"(",
									"fields": {
										"rect": { "x": 180, "y": 0, "width": 540, "height": 76 },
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
										"rect": { "x": 740, "y": 4 },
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
			"type": "GridImageWidget",
			"name": "Frame",
			"fields": {
				"anchor": { "x": 0.5, "y": 0.5 },
				"rect": { "x": -581, "y": -753, "width": 1162, "height": 1507 },
				"filename": "PANEL\\TCP_IP\\TCP_IP_PanelBG"
			},
			"children": [
				{
					"type": "TextBoxWidget",
					"name": "Title",
					"fields": {
						"rect": { "x": 91, "y": 64, "width": 972, "height": 71 },
						"style": "$StyleTitleBlock",
						"text": "TCP/IP MULTIPLAYER"
					}
				},
				{
					"type": "ButtonWidget",
					"name": "CloseButton",
					"fields": {
						"rect": { "x": 1075, "y": 9 },
						"filename": "PANEL\\closebtn_4x",
						"hoveredFrame": 3,
						"sound": "cursor_close_window_hd",
						"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:Close",
						"acceptsEscKeyEverywhere": true
					}
				},
				{
					"type": "TextBoxWidget",
					"name": "CharSummary",
					"fields": {
						"rect": { "x": 91, "y": 155, "width": 980, "height": 52 },
						"style": "$StyleSettingsCarousel",
						"text": ""
					}
				},
				{
					"type": "Widget",
					"name": "ModeTabs",
					"fields": {
						"rect": { "x": 131, "y": 225, "width": 900, "height": 121 }
					},
					"children": [
						{
							"type": "ButtonWidget",
							"name": "MpTabHostActive",
							"fields": {
								"rect": { "x": 174, "y": 0, "width": 266, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 0,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "HOST GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$TabsActiveTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabHost"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabHostInactive",
							"fields": {
								"rect": { "x": 174, "y": 0, "width": 266, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 1,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "HOST GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$TabsInactiveTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabHost"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabJoinActive",
							"fields": {
								"rect": { "x": 460, "y": 0, "width": 266, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 0,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "JOIN GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$TabsActiveTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabJoin"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpTabJoinInactive",
							"fields": {
								"rect": { "x": 460, "y": 0, "width": 266, "height": 121 },
								"filename": "Controller/Panel/Stash/V2/StashTabs",
								"normalFrame": 1,
								"hoveredFrame": 0,
								"pressedFrame": 0,
								"disabledFrame": 1,
								"textString": "JOIN GAME",
								"text/style": "$StyleFEButtonText",
								"textColor": "$TabsInactiveTextColor",
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:TabJoin"
							}
						}
					]
				},
				{
					"type": "Widget",
					"name": "HostTabContent",
					"fields": {
						"rect": { "x": 91, "y": 365, "width": 980, "height": 960 }
					},
					"children": [
						{
							"type": "TextBoxWidget",
							"name": "HostSectionTitle",
							"fields": {
								"rect": { "x": 0, "y": 0, "width": 980, "height": 56 },
								"style": "$StyleSettingsTitle",
								"text": "HOST GAME"
							}
						},
						{
							"type": "RectangleWidget",
							"name": "HostDivider",
							"fields": {
								"rect": { "x": 0, "y": 78, "width": 960, "height": 3 },
								"color": [ 0.58, 0.46, 0.25, 0.85 ]
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpDiffLabel",
							"fields": {
								"rect": { "x": 0, "y": 95, "width": 340, "height": 64 },
								"style": "$StyleSettingsText",
								"text": "Difficulty"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpDiffLeft",
							"fields": {
								"rect": { "x": 360, "y": 103 },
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
								"rect": { "x": 430, "y": 95, "width": 420, "height": 64 },
								"style": "$StyleSettingsCarousel",
								"text": "Normal"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpDiffRight",
							"fields": {
								"rect": { "x": 870, "y": 103 },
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
								"rect": { "x": 0, "y": 165, "width": 980, "height": 42 },
								"style": "$StyleSettingsText",
								"text": ""
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpPortLabel",
							"fields": {
								"rect": { "x": 0, "y": 245, "width": 340, "height": 64 },
								"style": "$StyleSettingsText",
								"text": "Port (1024-65535)"
							}
						},
						{
							"type": "ImageWidget",
							"name": "MpPortBg",
							"fields": {
								"rect": { "x": 360, "y": 225, "width": 610, "height": 110 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpPortFocusBtn",
							"fields": {
								"rect": { "x": 360, "y": 225, "width": 610, "height": 110 },
								"sound": "select",
								"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusPort"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpPortText",
							"fields": {
								"rect": { "x": 380, "y": 248, "width": 570, "height": 64 },
								"style": "$StyleSettingsNumeric",
								"text": "4000"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpLanLabel",
							"fields": {
								"rect": { "x": 0, "y": 395, "width": 340, "height": 64 },
								"style": "$StyleSettingsText",
								"text": "Your LAN Address"
							}
						},
						{
							"type": "ImageWidget",
							"name": "MpLanBg",
							"fields": {
								"rect": { "x": 360, "y": 375, "width": 610, "height": 100 },
								"filename": "PANEL\\TCP_IP\\TCP_IP_AddressBox"
							}
						},
						{
							"type": "TextBoxWidget",
							"name": "MpLanAddressText",
							"fields": {
								"rect": { "x": 380, "y": 393, "width": 570, "height": 64 },
								"style": "$StyleSettingsNumeric",
								"text": "127.0.0.1:4000"
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpCopyLanBtn",
							"fields": {
								"rect": { "x": 257, "y": 500 },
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
								"rect": { "x": 0, "y": 635, "width": 980, "height": 96 },
								"style": "$StyleSettingsText",
								"text": ""
							}
						},
						{
							"type": "ButtonWidget",
							"name": "MpHostActionBtn",
							"fields": {
								"rect": { "x": 257, "y": 770 },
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
						"rect": { "x": 91, "y": 365, "width": 980, "height": 960 }
					},
					"children": [
						{
							"type": "TextBoxWidget",
							"name": "JoinSectionTitle",
							"fields": {
								"rect": { "x": 0, "y": 0, "width": 980, "height": 56 },
								"style": "$StyleSettingsTitle",
								"text": "JOIN GAME"
							}
						},
						{
							"type": "RectangleWidget",
							"name": "JoinDivider",
							"fields": {
								"rect": { "x": 0, "y": 78, "width": 960, "height": 3 },
								"color": [ 0.58, 0.46, 0.25, 0.85 ]
							}
						},
						{
							"type": "Widget",
							"name": "JoinIdleContent",
							"fields": {
								"rect": { "x": 0, "y": 80, "width": 980, "height": 880 }
							},
							"children": [
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpLabel",
									"fields": {
										"rect": { "x": 0, "y": 0, "width": 980, "height": 48 },
										"style": "$StyleSettingsText",
										"text": "Server Address (IP or IP:Port)"
									}
								},
								{
									"type": "ImageWidget",
									"name": "MpJoinIpBg",
									"fields": {
										"rect": { "x": 185, "y": 56, "width": 610, "height": 110 },
										"filename": "PANEL\\TCP_IP\\TCP_IP_TextEntry"
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpJoinIpFocusBtn",
									"fields": {
										"rect": { "x": 185, "y": 56, "width": 610, "height": 110 },
										"sound": "select",
										"onClickMessage": "PanelManager:OpenPanel:OLMultiplayer:FocusJoinIp"
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpJoinIpText",
									"fields": {
										"rect": { "x": 205, "y": 79, "width": 570, "height": 64 },
										"style": "$StyleSettingsNumeric",
										"text": "127.0.0.1:4000"
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpJoinHint",
									"fields": {
										"rect": { "x": 0, "y": 174, "width": 980, "height": 56 },
										"style": "$StyleSettingsText",
										"text": ""
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpJoinActionBtn",
									"fields": {
										"rect": { "x": 257, "y": 238 },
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
										"rect": { "x": 0, "y": 365, "width": 980, "height": 52 },
										"style": "$StyleSettingsTitle",
										"text": "RECENT SERVERS"
									}
								},
								{
									"type": "RectangleWidget",
									"name": "RecentDivider",
									"fields": {
										"rect": { "x": 0, "y": 426, "width": 960, "height": 3 },
										"color": [ 0.58, 0.46, 0.25, 0.85 ]
									}
								},
								{
									"type": "TextBoxWidget",
									"name": "MpRecentEmpty",
									"fields": {
										"rect": { "x": 0, "y": 445, "width": 980, "height": 56 },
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
								"rect": { "x": 0, "y": 80, "width": 980, "height": 880 }
							},
							"children": [
								{
									"type": "TextBoxWidget",
									"name": "MpConnectingText",
									"fields": {
										"rect": { "x": 0, "y": 180, "width": 980, "height": 120 },
										"style": "$StyleSettingsTitle",
										"text": "Connecting..."
									}
								},
								{
									"type": "ButtonWidget",
									"name": "MpCancelConnectBtn",
									"fields": {
										"rect": { "x": 257, "y": 360 },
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
						"rect": { "x": 91, "y": 1355, "width": 980, "height": 72 },
						"style": "$StyleSettingsCarousel",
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
