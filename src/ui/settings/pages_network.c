#include "../panelbar/net_backend.h"
#include "backend_util.h"
#include "settings_backend.h"
#include "settings_common.h"

#include <stdio.h>
#include <string.h>

static SettingsVpnState g_vpn = {0};
static SettingsProxyState g_proxy = {0};
static SettingsSharingState g_sharing = {0};

/* ── Network: Wi-Fi ──────────────────────────────────────────────────────── */

void Settings_RenderWifiPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                             UiMouseState mouse) {
    (void)status;
    NetSnapshot net;
    NetBackend_GetSnapshot(&net);

    if (net.needPassword && strcmp(s->wifiTargetSsid, net.passwordSsid) != 0) {
        snprintf(s->wifiTargetSsid, sizeof(s->wifiTargetSsid), "%s", net.passwordSsid);
        s->wifiPassInput.buf[0] = '\0';
        s->wifiPassInput.focused = true;
    }

    if (net.statusError[0]) {
        Settings_Note("Wi-Fi connection", net.statusError, c);
    }
    CLAY(CLAY_ID("WifiCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (net.hasWifiAdapter) {
            s->switches[0].checked = net.wifiRadioOn;
            const char* sub = net.wifiUp
                                  ? Settings_Fmt("Connected to %s (%s)",
                                                 net.activeSsid[0] ? net.activeSsid : "Wi-Fi",
                                                 net.wifiIpv4[0] ? net.wifiIpv4 : "no IP")
                                  : (net.wifiRadioOn ? "Wireless adapter enabled" : "Wireless radio is off");
            if (Settings_SwitchRow(CLAY_ID("RowWifiRadio"), CLAY_ID("SwitchWifiRadio"), "Wi-Fi", sub, &s->switches[0],
                                   c, mouse)) {
                NetBackend_RequestWifiRadio(s->switches[0].checked);
            }
        } else {
            Settings_InfoRow(CLAY_STRING("Wi-Fi"), CLAY_STRING("No wireless adapter found"), CLAY_STRING("Unavailable"),
                             c);
        }

        if (net.hasWifiAdapter && net.wifiRadioOn && net.nmcliAvailable) {
            Settings_Divider(c->divider);
            if (net.busy) {
                Settings_InfoRow(CLAY_STRING("Networks"), CLAY_STRING("Waiting for NetworkManager"),
                                 CLAY_STRING("Working…"), c);
            } else if (Settings_ButtonRow(CLAY_ID("RowWifiScan"), CLAY_ID("BtnWifiScan"), "Nearby networks", "",
                                          "Scan again", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
                NetBackend_RequestRefresh(true);
            }
        }

        if (net.wifiUp) {
            Settings_Divider(c->divider);
            if (Settings_ButtonRow(CLAY_ID("RowWifiDisc"), CLAY_ID("BtnWifiDisc"), "Active connection",
                                   net.activeSsid[0] ? net.activeSsid : net.wifiIface, "Disconnect",
                                   BUTTON_VARIANT_OUTLINE, &s->btns[1], c, mouse)) {
                NetBackend_RequestWifiDisconnect();
            }
        }
    }

    if (s->wifiTargetSsid[0]) {
        CLAY(CLAY_ID("WifiPassCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 16, .right = 16, .top = 12, .bottom = 12},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 10},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->accent}}) {
            CLAY_TEXT(Settings_DynamicString(Settings_Fmt("Password for %s", s->wifiTargetSsid)),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 14, .textColor = c->text}));
            CLAY(CLAY_ID("WifiPwRow"), {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                                                  .childGap = 8,
                                                  .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                Settings_TextInputBox(CLAY_ID("WifiPwInput"), &s->wifiPassInput, "Enter Wi-Fi passphrase", true, 0.0f,
                                      s, c, mouse);
                if (Settings_ActionButton(CLAY_ID("BtnWifiPwJoin"), CLAY_STRING("Connect"), BUTTON_VARIANT_DARK, &s->btns[2], mouse)) {
                    if (s->wifiPassInput.buf[0]) {
                        NetBackend_RequestWifiConnect(s->wifiTargetSsid, s->wifiPassInput.buf);
                        NetBackend_ClearPasswordPrompt();
                        s->wifiTargetSsid[0] = '\0';
                        s->wifiPassInput.buf[0] = '\0';
                        s->wifiPassInput.focused = false;
                    } else {
                        Settings_SetError(s, "Enter the network password.");
                    }
                }
                if (Settings_ActionButton(CLAY_ID("BtnWifiPwCancel"), CLAY_STRING("Cancel"), BUTTON_VARIANT_OUTLINE, &s->btns[3],
                           mouse)) {
                    NetBackend_ClearPasswordPrompt();
                    s->wifiTargetSsid[0] = '\0';
                    s->wifiPassInput.buf[0] = '\0';
                    s->wifiPassInput.focused = false;
                }
            }
        }
    }

    if (net.hasWifiAdapter && net.wifiRadioOn) {
        Settings_SectionHeader("Available networks", c);
        CLAY(CLAY_ID("WifiListCard"),
             {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .padding = {.left = 10, .right = 10, .top = 6, .bottom = 6},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .cornerRadius = CLAY_CORNER_RADIUS(10),
              .backgroundColor = c->cardBg,
              .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
            if (net.wifiCount == 0) {
                Settings_InfoRow(CLAY_STRING("No networks"),
                                 Settings_DynamicString(net.nmcliAvailable ? "Click Rescan to search" : "nmcli not available"),
                                 CLAY_STRING("Empty"), c);
            } else {
                for (int i = 0; i < net.wifiCount; i++) {
                    const NetWifiNetwork* w = &net.wifiList[i];
                    const char* sub = Settings_Fmt("%d%% signal · %s", w->signal,
                                                   w->secured ? (w->secLabel[0] ? w->secLabel : "Secured") : "Open");
                    if (Settings_ChoiceRow(CLAY_IDI("WifiNet", i), i, w->ssid, sub, w->inUse ? "Connected" : "Connect",
                                           w->inUse, s, c, mouse)) {
                        if (!w->inUse) {
                            if (w->secured) {
                                snprintf(s->wifiTargetSsid, sizeof(s->wifiTargetSsid), "%s", w->ssid);
                                s->wifiPassInput.buf[0] = '\0';
                                Settings_UnfocusAllInputs(s);
                                s->wifiPassInput.focused = true;
                                Settings_FocusId(CLAY_ID("WifiPwInput"));
                                Settings_ScrollToTop();
                            } else {
                                NetBackend_RequestWifiConnect(w->ssid, NULL);
                            }
                        }
                    }
                }
            }
        }
    }

}

/* ── Network: Wired Network ──────────────────────────────────────────────── */

void Settings_RenderWiredPage(SettingsState* s, const SettingsColors* c, const SystemStatusSnapshot* status,
                              UiMouseState mouse) {
    NetSnapshot net;
    NetBackend_GetSnapshot(&net);

    const char* ethText = net.ethUp ? "Connected" : (net.hasEthAdapter ? "Disconnected" : "No adapter");
    (void)status;
    if (net.statusError[0]) {
        Settings_Note("Network status", net.statusError, c);
    }

    CLAY(CLAY_ID("WiredCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Ethernet adapter"),
                         Settings_DynamicString(net.ethIface[0] ? net.ethIface : "No wired interface"),
                         Settings_DynamicString(ethText), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Link & Speed"), CLAY_STRING("Cable status and link speed"),
                         Settings_DynamicString(net.ethCarrier
                                                    ? (net.ethSpeedMbps > 0 ? Settings_Fmt("%d Mbps", net.ethSpeedMbps)
                                                                            : "Cable connected")
                                                    : "Cable unplugged"),
                         c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("IPv4 Address"), CLAY_STRING("Assigned interface address"),
                         Settings_DynamicString(net.ethIpv4[0] ? net.ethIpv4 : "Unassigned"), c);

        if (net.hasEthAdapter && net.nmcliAvailable) {
            Settings_Divider(c->divider);
            if (Settings_ButtonRow(CLAY_ID("RowEthToggle"), CLAY_ID("BtnEthToggle"), "Wired connection",
                                   net.ethUp ? "Disconnect Ethernet interface" : "Bring up Ethernet connection",
                                   net.ethUp ? "Disconnect" : "Connect", BUTTON_VARIANT_OUTLINE, &s->btns[0], c,
                                   mouse)) {
                NetBackend_RequestEthConnect(!net.ethUp);
            }
        }
    }
}

/* ── Network: VPN ────────────────────────────────────────────────────────── */

void Settings_RenderVpnPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    if (!g_vpn.loaded) {
        Backend_RefreshVpns(&g_vpn);
    }

    CLAY(CLAY_ID("VpnCtrlCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        if (Settings_ButtonRow(CLAY_ID("RowVpnRefresh"), CLAY_ID("BtnVpnRefresh"), "VPN Profiles", g_vpn.statusMsg,
                               "Refresh", BUTTON_VARIANT_OUTLINE, &s->btns[0], c, mouse)) {
            Backend_RefreshVpns(&g_vpn);
        }
        if (XdeSystemTheme_HasCommand("nm-connection-editor") &&
            Settings_ButtonRow(CLAY_ID("VPNEditorRow"), CLAY_ID("VPNEditor"), "Manage profiles", "",
                               "Open NetworkManager", BUTTON_VARIANT_OUTLINE, &s->btns[1], c, mouse)) {
            const char* const args[] = {"nm-connection-editor", NULL};
            BackendUtil_RunDetached(args);
        }

        for (int i = 0; i < g_vpn.vpnCount; i++) {
            Settings_Divider(c->divider);
            SettingsVpnProfile* p = &g_vpn.vpns[i];
            if (Settings_ButtonRow(CLAY_IDI("VpnRow", i), CLAY_IDI("BtnVpn", i), p->name,
                                   Settings_Fmt("Type: %s · %s", p->type, p->active ? "Connected" : "Disconnected"),
                                   p->active ? "Disconnect" : "Connect",
                                   p->active ? BUTTON_VARIANT_DARK : BUTTON_VARIANT_OUTLINE, &s->btns[2 + i], c, mouse)) {
                bool connecting = !p->active;
                if (!Backend_ToggleVpn(&g_vpn, p->uuid, connecting)) {
                    Settings_SetError(s, connecting ? "The VPN could not connect." : "The VPN could not disconnect.");
                }
            }
        }
    }
}

/* ── Network: Proxy ──────────────────────────────────────────────────────── */

static void Proxy_CopyToInputs(SettingsState* s, const SettingsProxyState* model) {
    SDL_strlcpy(s->proxyHttpInput.buf, model->httpHost, sizeof(s->proxyHttpInput.buf));
    SDL_strlcpy(s->proxyHttpsInput.buf, model->httpsHost, sizeof(s->proxyHttpsInput.buf));
    SDL_strlcpy(s->proxySocksInput.buf, model->socksHost, sizeof(s->proxySocksInput.buf));
    SDL_strlcpy(s->proxyIgnoreInput.buf, model->ignoreHosts, sizeof(s->proxyIgnoreInput.buf));
    SDL_strlcpy(s->proxyPacInput.buf, model->pacUrl, sizeof(s->proxyPacInput.buf));
}

static void Proxy_Field(Clay_ElementId id, SettingsTextInput* input, const char* label, const char* example,
                        SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    CLAY_AUTO_ID({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 5}}) {
        Settings_RowText(Settings_DynamicString(label), CLAY_STRING(""), c);
        Settings_TextInputBox(id, input, example, false, 0, s, c, mouse);
    }
}

static const char* Proxy_Validate(const SettingsState* s, int mode) {
    const char* http = s->proxyHttpInput.buf;
    const char* https = s->proxyHttpsInput.buf;
    const char* socks = s->proxySocksInput.buf;
    const char* ignored = s->proxyIgnoreInput.buf;
    const char* pac = s->proxyPacInput.buf;
    if (mode == 1) {
        if (!*http && !*https && !*socks) {
            return "Enter at least one proxy address.";
        }
        if (!Backend_ValidProxyEndpoint(http) || !Backend_ValidProxyEndpoint(https) || !Backend_ValidProxyEndpoint(socks) ||
            strlen(http) >= sizeof(g_proxy.httpHost) || strlen(https) >= sizeof(g_proxy.httpsHost) ||
            strlen(socks) >= sizeof(g_proxy.socksHost)) {
            return "Enter each proxy as a host and port, for example proxy.example:8080.";
        }
        if (strpbrk(ignored, " \t\n\r'$\042\\") || strlen(ignored) >= sizeof(g_proxy.ignoreHosts)) {
            return "Use a comma-separated bypass list without spaces or quotes.";
        }
    }
    if (mode == 2) {
        const char* address = !strncmp(pac, "https://", 8) ? pac + 8 : !strncmp(pac, "http://", 7) ? pac + 7 : "";
        if (!*address || *address == '/' || strpbrk(pac, " \t\n\r")) {
            return "Enter an HTTP or HTTPS address for the automatic configuration.";
        }
    }
    return NULL;
}

void Settings_RenderProxyPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static int draftMode;
    static const char* error;
    if (!g_proxy.loaded) {
        Backend_LoadProxy(&g_proxy);
        draftMode = SDL_clamp(g_proxy.mode, 0, 2);
        Proxy_CopyToInputs(s, &g_proxy);
    }
    CLAY(CLAY_ID("ProxyCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = {.left = 16, .right = 16, .top = 4, .bottom = 14}, .childGap = 11},
          .cornerRadius = CLAY_CORNER_RADIUS(12), .backgroundColor = c->cardBg,
          .border = {.width = {1, 1, 1, 1, 0}, .color = c->border}}) {
        const Clay_String modes[] = {CLAY_STRING("Off"), CLAY_STRING("Manual"), CLAY_STRING("Automatic")};
        int picked;
        if (Settings_SegmentedRow(CLAY_ID("ProxyMode"), 40, CLAY_STRING("Connection method"),
                                  CLAY_STRING("Affects apps that use your desktop or session proxy settings."),
                                  modes, 3, draftMode, s, 92, c, mouse, &picked)) {
            draftMode = picked;
            error = NULL;
            Settings_UnfocusAllInputs(s);
        }
        if (draftMode == 1) {
            Proxy_Field(CLAY_ID("ProxyHTTP"), &s->proxyHttpInput, "HTTP proxy", "proxy.example:8080", s, c, mouse);
            Proxy_Field(CLAY_ID("ProxyHTTPS"), &s->proxyHttpsInput, "HTTPS proxy", "proxy.example:8080", s, c, mouse);
            Proxy_Field(CLAY_ID("ProxySOCKS"), &s->proxySocksInput, "SOCKS proxy", "proxy.example:1080", s, c, mouse);
            Proxy_Field(CLAY_ID("ProxyExceptions"), &s->proxyIgnoreInput, "Bypass proxy for",
                        "localhost,127.0.0.1,::1", s, c, mouse);
        } else if (draftMode == 2) {
            Proxy_Field(CLAY_ID("ProxyPAC"), &s->proxyPacInput, "Configuration URL",
                        "https://example.com/proxy.pac", s, c, mouse);
        }
        if (error) {
            CLAY_TEXT(Settings_DynamicString(error),
                      CLAY_TEXT_CONFIG({.fontId = FONT_ID_GOOGLE_SANS, .fontSize = 13, .textColor = c->danger}));
        }

        CLAY_AUTO_ID({.layout = {.childGap = 8}}) {
            if (Settings_ActionButton(CLAY_ID("ProxySave"), CLAY_STRING("Save proxy"), BUTTON_VARIANT_DARK,
                                      &s->btns[0], mouse)) {
                error = Proxy_Validate(s, draftMode);
                if (!error) {
                    SettingsProxyState candidate = g_proxy;
                    candidate.mode = draftMode;
                    if (draftMode == 1) {
                        SDL_strlcpy(candidate.httpHost, s->proxyHttpInput.buf, sizeof(candidate.httpHost));
                        SDL_strlcpy(candidate.httpsHost, s->proxyHttpsInput.buf, sizeof(candidate.httpsHost));
                        SDL_strlcpy(candidate.socksHost, s->proxySocksInput.buf, sizeof(candidate.socksHost));
                        SDL_strlcpy(candidate.ignoreHosts, s->proxyIgnoreInput.buf, sizeof(candidate.ignoreHosts));
                    } else if (draftMode == 2) {
                        SDL_strlcpy(candidate.pacUrl, s->proxyPacInput.buf, sizeof(candidate.pacUrl));
                    }
                    bool desktopApplied;
                    if (Backend_ApplyProxy(&candidate, &desktopApplied)) {
                        g_proxy = candidate;
                        if (desktopApplied) {
                            Settings_SetToast(s, "Proxy saved. Some applications may need to restart.");
                        } else {
                            Settings_SetError(s, "Proxy files saved. Desktop proxy integration is unavailable.");
                        }
                    } else {
                        error = "Could not write the proxy configuration.";
                    }
                }
            }
            if (Settings_ActionButton(CLAY_ID("ProxyDiscard"), CLAY_STRING("Discard edits"), BUTTON_VARIANT_OUTLINE,
                                      &s->btns[1], mouse)) {
                draftMode = SDL_clamp(g_proxy.mode, 0, 2);
                Proxy_CopyToInputs(s, &g_proxy);
                error = NULL;
            }
        }
    }
}

/* ── Network: Sharing ────────────────────────────────────────────────────── */

void Settings_RenderSharingPage(SettingsState* s, const SettingsColors* c, UiMouseState mouse) {
    static Uint64 refreshedAt;
    Uint64 now = SDL_GetTicks();
    if (!g_sharing.loaded || now - refreshedAt >= 1000) {
        bool wasSharing = g_sharing.httpShareActive;
        Backend_RefreshSharing(&g_sharing);
        refreshedAt = now;
        if (wasSharing && !g_sharing.httpShareActive) {
            Settings_SetError(s, "File sharing stopped. Check that the local address and port are available.");
        }
    }

    CLAY(CLAY_ID("SharingCard"),
         {.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .padding = {.left = 16, .right = 16, .top = 2, .bottom = 2},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .cornerRadius = CLAY_CORNER_RADIUS(10),
          .backgroundColor = c->cardBg,
          .border = {.width = {.left = 1, .right = 1, .top = 1, .bottom = 1}, .color = c->border}}) {
        Settings_InfoRow(CLAY_STRING("Computer name"), CLAY_STRING("Network hostname"),
                         Settings_DynamicString(g_sharing.hostname), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Local IPv4"), CLAY_STRING("Address on local network"),
                         Settings_DynamicString(g_sharing.localIp), c);
        Settings_Divider(c->divider);
        s->switches[0].checked = g_sharing.httpShareActive;
        const char* httpSub = g_sharing.httpShareActive
            ? Settings_Fmt("Open http://%s:8088 from another device. Closing Settings stops sharing.", g_sharing.localIp)
            : "Devices on your network can read files in your Public folder while sharing is on.";
        if (Settings_SwitchRow(CLAY_ID("RowHttpShare"), CLAY_ID("SwitchHttpShare"), "Share Public folder",
                               httpSub, &s->switches[0], c, mouse) && !Backend_ToggleHttpShare(&g_sharing)) {
            Settings_SetError(s, "Sharing requires a Public folder, a local connection and Python 3.");
        }
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Remote login (SSH)"), CLAY_STRING("OpenSSH server daemon"),
                         Settings_DynamicString(g_sharing.sshActive ? "Running" : "Stopped"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("SMB File Sharing"), CLAY_STRING("Samba Windows network shares"),
                         Settings_DynamicString(g_sharing.sambaActive ? "Running" : "Stopped"), c);
        Settings_Divider(c->divider);
        Settings_InfoRow(CLAY_STRING("Screen Sharing (VNC)"), CLAY_STRING("x11vnc / wayvnc remote desktop"),
                         Settings_DynamicString(g_sharing.vncActive ? "Running" : "Stopped"), c);
    }
}
