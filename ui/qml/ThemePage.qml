// 设置页的“主题”分区。每次只提交正在编辑的字段，主题选择不会覆盖尚未保存的监听或配对表单。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs as Native

ColumnLayout {
    id: page
    required property var shell
    readonly property var theme: shell.theme
    readonly property var local: shell.local
    readonly property bool stacked: width < theme.px(460)
    readonly property string picture: local.chatBackground || ""
    readonly property color chosenAccent: local.accentColor || "#22674d"
    readonly property var languageCodes: ["zh-CN", "zh-TW", "en", "ja"]
    readonly property string currentLanguage: String(local.language || "zh-CN").replace(/^en-.*/i, "en").replace(/^ja-.*/i, "ja")
    readonly property var families: Qt.fontFamilies()
    spacing: 14

    function save(key, value) {
        const change = {};
        change[key] = value;
        return shell.cmd("saveLocal", change) !== false;
    }

    function pictureName() {
        const name = picture.split("/").pop();
        try { return decodeURIComponent(name); } catch (error) { return name; }
    }

    Native.ColorDialog {
        id: colors
        title: qsTr("选择主题色")
        onAccepted: page.save("accentColor", selectedColor.toString())
    }
    Native.FileDialog {
        id: images
        title: qsTr("选择会话背景图片")
        fileMode: Native.FileDialog.OpenFile
        nameFilters: [qsTr("图片文件 (*.png *.jpg *.jpeg *.bmp *.webp)")]
        onAccepted: page.save("chatBackground", selectedFile.toString())
    }

    component Group: Rectangle {
        id: group
        property string title
        default property alias settings: entries.data
        Layout.fillWidth: true
        implicitHeight: entries.implicitHeight + 32
        color: page.theme.surface
        border.color: page.theme.border
        radius: 12
        ColumnLayout {
            id: entries
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            spacing: 12
            Label {
                Layout.fillWidth: true
                text: group.title
                color: page.theme.text
                font.pixelSize: page.theme.px(18)
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
        }
    }

    // 窗口变窄或字号变大时，字段名与控件分两行，让滑块和下拉框仍有足够的操作宽度。
    component SettingRow: GridLayout {
        id: row
        required property string caption
        default property alias controls: cell.data
        Layout.fillWidth: true
        columns: page.stacked ? 1 : 2
        columnSpacing: 16
        rowSpacing: 5
        Label {
            Layout.fillWidth: true
            text: row.caption
            color: page.theme.text
            wrapMode: Text.Wrap
        }
        RowLayout {
            id: cell
            Layout.fillWidth: true
            Layout.preferredWidth: page.stacked ? -1 : page.theme.px(248)
            Layout.maximumWidth: page.stacked ? Infinity : page.theme.px(248)
            spacing: 8
        }
    }

    component PercentSetting: SettingRow {
        id: percent
        required property string preference
        required property int fallback
        property alias sliderName: slider.objectName
        readonly property int savedValue: page.local[preference] ?? fallback
        readonly property real previewValue: slider.value
        // 拖动时连续预览，松手后写一次配置。键盘与无障碍控件也通过 moved 提交变更。
        function commit() {
            if (!slider.changedByUser)
                return;
            slider.changedByUser = false;
            const value = Math.round(slider.value);
            if (value !== savedValue && !page.save(preference, value))
                slider.value = savedValue;
        }
        onSavedValueChanged: if (!slider.pressed && !slider.changedByUser) slider.value = savedValue
        Slider {
            id: slider
            property bool changedByUser: false
            Layout.fillWidth: true
            Layout.minimumWidth: 50
            Accessible.name: percent.caption
            from: 0
            to: 100
            stepSize: 1
            snapMode: Slider.SnapAlways
            Component.onCompleted: value = percent.savedValue
            onMoved: {
                changedByUser = true;
                if (!pressed)
                    percent.commit();
            }
            onPressedChanged: if (!pressed) percent.commit()
        }
        Label {
            Layout.minimumWidth: previewWidth.implicitWidth
            horizontalAlignment: Text.AlignRight
            text: Math.round(slider.value) + "%"
            color: page.theme.muted
            Label { id: previewWidth; visible: false; text: "100%" }
        }
    }

    component ModeButton: RadioButton {
        id: option
        required property string mode
        ButtonGroup.group: modeGroup
        checked: (page.local.themeMode || "system") === mode
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        leftPadding: 14
        rightPadding: 14
        topPadding: 7
        bottomPadding: 7
        indicator: null
        implicitWidth: Math.max(page.theme.px(72), modeText.implicitWidth + leftPadding + rightPadding)
        implicitHeight: Math.max(34, modeText.implicitHeight + topPadding + bottomPadding)
        width: Math.min(implicitWidth, modeOptions.width)
        contentItem: Text {
            id: modeText
            text: option.text
            textFormat: Text.PlainText
            font: option.font
            color: option.checked ? page.theme.accentText : page.theme.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
        background: Rectangle {
            radius: 8
            color: option.checked ? page.theme.accent : option.hovered ? page.theme.hover : page.theme.inset
            border.color: option.visualFocus ? page.theme.text : option.checked ? page.theme.accent : page.theme.border
            border.width: option.visualFocus ? 2 : 1
        }
        onClicked: {
            if (!page.save("themeMode", mode))
                modeGroup.checkedButton = modeGroup.buttons.find(button => button.mode === (page.local.themeMode || "system"));
        }
    }

    // 步进按钮的外边缘留出背景圆角，点击范围仍覆盖原来的整块 40 像素按钮。
    component FontStep: Item {
        required property var spin
        required property bool increment
        readonly property var step: increment ? spin.up : spin.down
        implicitWidth: 40
        implicitHeight: 40
        height: spin.height
        x: increment !== spin.mirrored ? spin.width - width : 0
        Rectangle {
            anchors.fill: parent
            anchors.margins: 3
            radius: 4
            color: parent.step.pressed ? parent.spin.palette.midlight
                : parent.step.hovered ? parent.spin.palette.alternateBase : "transparent"
        }
        Rectangle {
            anchors.centerIn: parent
            width: 14
            height: 2
            color: parent.enabled ? parent.spin.palette.windowText : parent.spin.palette.active.placeholderText
        }
        Rectangle {
            visible: parent.increment
            anchors.centerIn: parent
            width: 2
            height: 14
            color: parent.enabled ? parent.spin.palette.windowText : parent.spin.palette.active.placeholderText
        }
    }

    Group {
        title: qsTr("界面外观")
        Label {
            Layout.fillWidth: true
            text: qsTr("显示模式")
            color: page.theme.text
        }
        ButtonGroup { id: modeGroup }
        // 三种模式始终可见。各按钮按当前字体和译文取宽；一行放不下时，后续按钮换到下一行。
        Flow {
            id: modeOptions
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: 0
            spacing: 4
            ModeButton { objectName: "themeModeSystem"; mode: "system"; text: qsTr("跟随系统") }
            ModeButton { objectName: "themeModeLight"; mode: "light"; text: qsTr("浅色") }
            ModeButton { objectName: "themeModeDark"; mode: "dark"; text: qsTr("深色") }
        }
        SettingRow {
            caption: qsTr("主题色")
            Rectangle {
                Layout.preferredWidth: page.theme.px(26)
                Layout.preferredHeight: width
                radius: width / 2
                color: page.chosenAccent
                border.color: page.theme.border
            }
            Label {
                Layout.fillWidth: true
                text: page.chosenAccent.toString().toUpperCase()
                elide: Text.ElideRight
                color: page.theme.muted
            }
            ActionButton {
                objectName: "selectAccent"
                text: qsTr("选择颜色…")
                onClicked: {
                    colors.selectedColor = page.chosenAccent;
                    colors.open();
                }
            }
        }
    }

    Group {
        title: qsTr("字体与语言")
        SettingRow {
            caption: qsTr("界面字体")
            FluentComboBox {
                objectName: "themeFontFamily"
                Layout.fillWidth: true
                Accessible.name: qsTr("界面字体")
                model: page.families
                currentIndex: page.families.indexOf(page.theme.family)
                displayText: currentIndex < 0 ? page.theme.family : currentText
                onActivated: index => {
                    if (!page.save("fontFamily", page.families[index]))
                        currentIndex = Qt.binding(() => page.families.indexOf(page.theme.family));
                }
            }
        }
        SettingRow {
            caption: qsTr("字号（像素）")
            SpinBox {
                id: fontSizeSpin
                objectName: "themeFontSize"
                Layout.fillWidth: true
                Accessible.name: qsTr("字号（像素）")
                from: 12
                to: 22
                value: page.theme.baseSize
                editable: true
                hoverEnabled: true
                // 焦点由整个步进框的底边提示，中央文本框保留数字验证和原生编辑菜单。
                contentItem: TextField {
                    z: 2
                    background: null
                    padding: 6
                    leftPadding: 6
                    rightPadding: 6
                    text: fontSizeSpin.displayText
                    font: fontSizeSpin.font
                    horizontalAlignment: TextInput.AlignHCenter
                    verticalAlignment: TextInput.AlignVCenter
                    readOnly: !fontSizeSpin.editable
                    validator: fontSizeSpin.validator
                    inputMethodHints: fontSizeSpin.inputMethodHints
                    activeFocusOnTab: false
                }
                background: FluentInputBackground { control: fontSizeSpin; implicitWidth: 140 }
                up.indicator: FontStep { spin: fontSizeSpin; increment: true }
                down.indicator: FontStep { spin: fontSizeSpin; increment: false }
                onValueModified: if (!page.save("fontSize", value))
                    value = Qt.binding(() => page.theme.baseSize)
            }
        }
        SettingRow {
            caption: qsTr("界面语言")
            FluentComboBox {
                objectName: "themeLanguage"
                Layout.fillWidth: true
                Accessible.name: qsTr("界面语言")
                // 各语言始终用其本名显示，切错语言时也能找到原来的选项。
                model: ["简体中文", "正體中文", "English", "日本語"]
                currentIndex: Math.max(0, page.languageCodes.indexOf(page.currentLanguage))
                onActivated: index => {
                    if (!page.save("language", page.languageCodes[index]))
                        currentIndex = Qt.binding(() => Math.max(0, page.languageCodes.indexOf(page.currentLanguage)));
                }
            }
        }
    }

    Group {
        title: qsTr("会话背景")
        SettingRow {
            caption: qsTr("背景图片")
            Flow {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                spacing: 6
                ActionButton {
                    objectName: "selectBackground"
                    width: Math.min(implicitWidth, parent.width)
                    text: qsTr("选择图片…")
                    symbol: "folder"
                    onClicked: images.open()
                }
                ActionButton {
                    objectName: "clearBackground"
                    width: Math.min(implicitWidth, parent.width)
                    text: qsTr("清除图片")
                    enabled: !!page.picture
                    subtle: true
                    onClicked: page.save("chatBackground", "")
                }
            }
        }
        Label {
            visible: !!page.picture
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: page.pictureName()
            elide: Text.ElideMiddle
            color: page.theme.muted
            font.pixelSize: page.theme.px(12)
            HoverHandler { id: pictureHover }
            AppToolTip { text: page.picture; visible: pictureHover.hovered }
        }
        PercentSetting {
            id: opacitySetting
            caption: qsTr("图片不透明度")
            preference: "backgroundOpacity"
            sliderName: "backgroundOpacity"
            fallback: 30
        }
        PercentSetting {
            id: blurSetting
            caption: qsTr("高斯模糊强度")
            preference: "backgroundBlur"
            sliderName: "backgroundBlur"
            fallback: 0
        }
        Rectangle {
            visible: !!page.picture
            Layout.fillWidth: true
            implicitHeight: page.theme.px(106)
            color: page.theme.chatCanvas
            clip: true
            ChatBackground {
                anchors.fill: parent
                source: page.picture
                imageOpacity: opacitySetting.previewValue / 100
                blurPercent: blurSetting.previewValue
            }
            Label {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 16
                padding: 9
                text: qsTr("会话背景预览")
                color: page.theme.text
                background: Rectangle { radius: 8; color: page.theme.surface; border.color: page.theme.border }
            }
        }
    }
}
