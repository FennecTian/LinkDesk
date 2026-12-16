// 将后端数组按业务编号同步到列表。进度更新只改已有行，保留焦点、滚动位置和异步图片。
import QtQuick

ListModel {
    required property var rows
    property var keyFor: row => row.id
    property var records: new Map()
    property var order: []

    function synchronize() {
        const byKey = new Map();
        rows.forEach((row, index) => byKey.set(String(keyFor(row) ?? index), row));
        records = byKey;
        const keys = Array.from(byKey.keys());
        // 进度刷新时顺序相同。仅可见委托读取新行，无须将整份历史和嵌套附件复制进 ListModel。
        if (keys.length === order.length && keys.every((key, index) => order[index] === key))
            return;
        const current = order.slice();
        const existing = new Set(current);
        for (let i = current.length - 1; i >= 0; --i) {
            if (byKey.has(current[i])) continue;
            remove(i);
            current.splice(i, 1);
        }
        for (let i = 0; i < keys.length; ++i) {
            const key = keys[i];
            if (current[i] === key) continue;
            if (existing.has(key)) {
                const match = current.indexOf(key, i + 1);
                move(match, i, 1);
                current.splice(match, 1);
            } else
                insert(i, {rowKey: key});
            current.splice(i, 0, key);
        }
        order = keys;
    }
    onRowsChanged: if (rows) synchronize()
    Component.onCompleted: synchronize()
}
