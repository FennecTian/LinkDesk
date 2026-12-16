// 系统分享使用原生层保存的批次和附件编号。局部更新正在导入的行，保留滚动位置和按钮焦点。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ListView {
    id: list
    required property var shell
    readonly property var snapshot: shell.androidDraft
    objectName: "androidShareList"
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    model: ListModel { id: rows }
    ScrollBar.vertical: ScrollBar {}

    function updateRows() {
        const desired = [];
        const items = snapshot.items || [];
        for (const batch of snapshot.batches || []) {
            const members = items.filter(item => item.batchId === batch.id);
            desired.push({key: "b-" + batch.id, identifier: batch.id, batchRow: true,
                          fileCount: members.length, filename: "", errorText: "", importState: "",
                          previewPath: "", bytesCopied: 0, totalBytes: -1});
            for (const item of members) {
                const mime = (item.mime || "").toLowerCase();
                const photo = mime.startsWith("image/") || ((!mime || mime === "application/octet-stream")
                              && /\.(png|jpe?g|webp|gif|bmp|heic|heif|avif)$/i.test(item.name));
                desired.push({key: "i-" + item.id, identifier: item.id, batchRow: false,
                              fileCount: 0, filename: item.name, errorText: item.error || "", importState: item.state,
                              previewPath: item.state === "ready" && photo ? item.path : "",
                              bytesCopied: Number(item.bytes || 0), totalBytes: Number(item.total ?? -1)});
            }
        }
        for (let i = 0; i < desired.length; ++i) {
            const next = desired[i];
            let index = i;
            while (index < rows.count && rows.get(index).key !== next.key) ++index;
            if (index === rows.count)
                rows.insert(i, next);
            else {
                if (i !== index) rows.move(index, i, 1);
                rows.set(i, next);
            }
        }
        if (rows.count > desired.length)
            rows.remove(desired.length, rows.count - desired.length);
    }
    onSnapshotChanged: if (snapshot) updateRows()
    Component.onCompleted: updateRows()

    delegate: RowLayout {
        id: row
        required property string identifier
        required property bool batchRow
        required property int fileCount
        required property string filename
        required property string errorText
        required property string importState
        required property string previewPath
        required property real bytesCopied
        required property real totalBytes
        width: list.width
        spacing: 4
        Image {
            objectName: "sharePreview-" + row.identifier
            visible: status === Image.Ready
            Layout.preferredWidth: 48
            Layout.preferredHeight: 48
            asynchronous: true
            sourceSize: Qt.size(Math.ceil(48 * Screen.devicePixelRatio), Math.ceil(48 * Screen.devicePixelRatio))
            fillMode: Image.PreserveAspectFit
            source: row.previewPath ? list.shell.localUrl(row.previewPath) : ""
            Accessible.ignored: true
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 1
            Label {
                Layout.fillWidth: true
                text: row.batchRow ? (row.fileCount ? qsTr("分享的附件（%1）").arg(row.fileCount) : qsTr("分享的文字")) : row.filename
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                font.bold: row.batchRow
            }
            Label {
                visible: row.importState === "failed" || row.importState === "copying"
                Layout.fillWidth: true
                text: row.importState === "failed" ? (row.errorText ? qsTranslate("Runtime", row.errorText) : qsTr("无法读取，请重新选择"))
                    : row.importState !== "copying" ? "" : row.totalBytes >= 0
                    ? qsTr("正在导入 %1 / %2").arg(list.shell.bytes(row.bytesCopied)).arg(list.shell.bytes(row.totalBytes))
                    : qsTr("正在导入 %1").arg(list.shell.bytes(row.bytesCopied))
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: row.importState === "failed" ? list.shell.theme.danger : list.shell.theme.muted
            }
        }
        ActionButton {
            visible: row.importState === "failed"
            objectName: "retryShare-" + row.identifier
            text: qsTr("重选")
            onClicked: list.shell.cmd("retryAndroidItem", {id: row.identifier})
        }
        ActionButton {
            objectName: "removeShare-" + row.identifier
            subtle: true
            text: row.batchRow ? qsTr("取消本批") : ""
            symbol: row.batchRow ? "" : "close"
            hint: row.batchRow ? text : qsTr("移除此附件")
            onClicked: list.shell.cmd(row.batchRow ? "cancelAndroidBatch" : "removeAndroidItem", {id: row.identifier})
        }
    }
}
