// 在同一入口按地址请求配对，或核对邀请/身份卡后建立信任。
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Sheet {
    id: dialog
    required property var shell
    property var review: ({})
    readonly property bool invitation: !!review.invite || review.type === "invite"
    readonly property bool admissionRequired: !!review.id && !!shell.local.whitelistEnabled
                                              && (shell.local.whitelist || []).indexOf(review.id) < 0
    heading: qsTranslate("SettingsPage", "添加设备")
    onAboutToShow: {
        methods.currentIndex = 0;
        address.clear();
        card.clear();
        overrideHost.clear();
        overridePort.text = "48320";
        direct.checked = true;
        admit.checked = false;
        review = {};
    }
    onOpened: address.forceActiveFocus()

    function importCard() {
        const text = card.text.trim();
        if (!review.id) {
            const identity = shell.cmd("inspectCard", {card: text});
            if (identity && identity.id)
                review = identity;
            else
                shell.say(qsTranslate("SettingsPage", "无法读取设备身份，请粘贴对方复制的完整内容"));
            return;
        }
        const ok = invitation ? shell.cmd("requestPair", {card: text, admit: admit.checked})
                              : shell.cmd("addChannel", {card: text, direct: direct.checked, admit: admit.checked,
                                  host: overrideHost.text.trim(), port: Number(overridePort.text)});
        if (ok !== false)
            close();
    }

    contentItem: ColumnLayout {
        spacing: 10
        TabBar {
            id: methods
            objectName: "addDeviceMethod"
            Layout.fillWidth: true
            TabButton { text: qsTr("按地址配对") }
            TabButton { objectName: "addByCard"; text: qsTr("邀请或身份卡") }
        }
        ScrollView {
            id: scroll
            objectName: "addDeviceScroll"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(form.implicitHeight, Math.max(95, dialog.shell.height - 245))
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: form
                width: scroll.availableWidth
                spacing: 9
                ColumnLayout {
                    visible: methods.currentIndex === 0
                    Layout.fillWidth: true
                    spacing: 9
                    FormField {
                        Layout.fillWidth: true
                        label: qsTr("对方地址")
                        FluentTextField {
                            id: address
                            objectName: "addressPairEndpoint"
                            Accessible.name: qsTr("对方地址")
                            Layout.fillWidth: true
                            placeholderText: qsTr("例如 192.168.1.101:48320 或 [::1]:48320")
                            onAccepted: if (pair.enabled) pair.clicked()
                        }
                    }
                    ActionButton {
                        id: pair
                        objectName: "pairByAddress"
                        text: qsTranslate("SettingsPage", "请求建立通道")
                        primary: true
                        enabled: !!address.text.trim()
                        onClicked: dialog.shell.cmd("pairAddress", {address: address.text.trim()})
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !!text
                        text: dialog.shell.local.pairStatus || ""
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                    }
                    FormField {
                        Layout.fillWidth: true
                        label: qsTranslate("SettingsPage", "收到通道请求时")
                        FluentComboBox {
                            objectName: "addressPairMode"
                            Layout.fillWidth: true
                            readonly property var modes: ["prompt", "auto", "manual"]
                            model: [qsTranslate("SettingsPage", "弹窗提示"), qsTranslate("SettingsPage", "总是同意"),
                                    qsTranslate("SettingsPage", "只允许手动交换身份卡")]
                            currentIndex: modes.indexOf(dialog.shell.local.pairMode || "prompt")
                            onActivated: index => {
                                if (dialog.shell.cmd("saveLocal", {pairMode: modes[index]}) === false)
                                    currentIndex = Qt.binding(() => modes.indexOf(dialog.shell.local.pairMode || "prompt"));
                            }
                        }
                    }
                }
                ColumnLayout {
                    visible: methods.currentIndex === 1
                    Layout.fillWidth: true
                    spacing: 9
                    FormField {
                        Layout.fillWidth: true
                        label: qsTranslate("SettingsPage", "对方的邀请或身份卡")
                        ScrollView {
                            objectName: "pairCardViewport"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: 0
                            Layout.minimumHeight: dialog.shell.theme.px(80)
                            Layout.preferredHeight: Layout.minimumHeight
                            Layout.maximumHeight: Layout.minimumHeight
                            contentWidth: availableWidth
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                            clip: true
                            FluentTextArea {
                                id: card
                                objectName: "pairCard"
                                Accessible.name: qsTranslate("SettingsPage", "邀请或身份卡")
                                wrapMode: TextEdit.WrapAnywhere
                                placeholderText: qsTranslate("SettingsPage", "粘贴完整邀请或身份卡")
                                onTextChanged: {
                                    dialog.review = {};
                                    admit.checked = false;
                                }
                            }
                        }
                    }
                    FluentSwitch {
                        id: direct
                        visible: !dialog.invitation
                        text: qsTranslate("SettingsPage", "建立直接邻居通道")
                        checked: true
                    }
                    RowLayout {
                        visible: direct.checked && !dialog.invitation
                        Layout.fillWidth: true
                        FormField {
                            Layout.fillWidth: true
                            label: qsTranslate("SettingsPage", "对方的监听地址")
                            FluentTextField {
                                id: overrideHost
                                Layout.fillWidth: true
                                placeholderText: qsTranslate("SettingsPage", "留空使用身份卡中的地址")
                            }
                        }
                        FormField {
                            Layout.preferredWidth: 86
                            label: qsTranslate("SettingsPage", "TCP 端口")
                            FluentTextField {
                                id: overridePort
                                Layout.fillWidth: true
                                validator: IntValidator { bottom: 1; top: 65535 }
                            }
                        }
                    }
                    Label {
                        visible: !direct.checked && !dialog.invitation
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: dialog.shell.theme.muted
                        text: qsTranslate("SettingsPage", "仅信任该终端身份。与它的消息通过已配置的中继通道传递。")
                    }
                    Label {
                        visible: !!dialog.review.id
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                        textFormat: Text.PlainText
                        text: qsTranslate("SettingsPage", "设备  ") + (dialog.review.name || "") + "\nUUID  "
                            + (dialog.review.id || "") + qsTranslate("SettingsPage", "\n公钥指纹  ") + (dialog.review.fingerprint || "")
                    }
                    FluentSwitch {
                        id: admit
                        visible: dialog.admissionRequired
                        text: qsTranslate("SettingsPage", "将此身份加入本范围白名单")
                    }
                    ActionButton {
                        objectName: "confirmCard"
                        text: !dialog.review.id ? qsTranslate("SettingsPage", "查看身份与指纹")
                            : dialog.invitation ? qsTranslate("SettingsPage", "确认指纹并申请配对")
                            : direct.checked ? qsTranslate("SettingsPage", "确认身份并添加通道") : qsTranslate("SettingsPage", "信任此终端")
                        primary: true
                        enabled: !!card.text.trim() && (dialog.invitation || !direct.checked || !overrideHost.text.trim() || overridePort.acceptableInput)
                                 && (!dialog.admissionRequired || admit.checked)
                        onClicked: dialog.importCard()
                    }
                }
            }
        }
        ActionButton {
            Layout.alignment: Qt.AlignRight
            text: qsTr("关闭")
            onClicked: dialog.close()
        }
    }
}
