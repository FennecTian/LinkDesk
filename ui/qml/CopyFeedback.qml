// 时间线会随传输进度重建气泡。按消息和附件编号计时，让勾号跟随原来的按钮。
import QtQuick

Timer {
    property var deadlines: ({})
    function confirm(key) {
        const next = Object.assign({}, deadlines);
        next[key] = Date.now() + 2000;
        update(next);
    }
    function update(next) {
        const now = Date.now();
        let earliest = Infinity;
        for (const key of Object.keys(next)) {
            if (next[key] <= now)
                delete next[key];
            else
                earliest = Math.min(earliest, next[key]);
        }
        deadlines = next;
        if (earliest !== Infinity) {
            interval = Math.max(1, earliest - now);
            restart();
        }
    }
    onTriggered: update(Object.assign({}, deadlines))
}
