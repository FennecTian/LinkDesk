package org.linkdesk.app

import android.content.Context
import android.content.pm.PackageManager
import android.database.Cursor
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import android.net.Uri
import android.os.CancellationSignal
import android.os.OperationCanceledException
import android.os.Process
import android.os.SystemClock
import android.provider.OpenableColumns
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.system.StructPollfd
import android.content.Intent
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.lang.ref.WeakReference
import java.util.UUID
import java.util.concurrent.Executors

/** Android 草稿数据库属于应用私有目录。调用者包括 Android UI 线程、Qt GUI 线程和一个顺序复制线程。 */
object MobileDraft {
    @Volatile private lateinit var app: Context
    private lateinit var db: SQLiteDatabase
    private lateinit var root: File
    private var activity = WeakReference<LinkDeskActivity>(null)
    private var storageAllowed = false
    private var memoryNoticeId = ""
    private var memoryNoticeText = ""
    private val copies = Executors.newSingleThreadExecutor()
    private val intake = Executors.newSingleThreadExecutor()
    private val cancellations = Executors.newSingleThreadExecutor()
    private val running = mutableMapOf<String, ImportCancellation>()
    @Volatile private var quotaBytes = 2L * 1024 * 1024 * 1024

    private class ImportCancellation {
        val signal = CancellationSignal()
        @Volatile var cancelled = false

        fun check() {
            if (cancelled) throw OperationCanceledException()
        }

        // 云端来源常通过管道或 socket 顺序返回内容。它可以长时间不写入任何字节，
        // 故在 read 之前有界等待，而非等第一次 read 返回后才能处理“移除”。
        fun awaitReadable(fds: Array<StructPollfd>?) {
            check()
            if (fds == null) return
            while (true) {
                try {
                    if (Os.poll(fds, 200) > 0) {
                        check()
                        return // 包括 HUP/ERR，让原始流正常报告 EOF 或提供者错误。
                    }
                } catch (error: ErrnoException) {
                    if (error.errno != OsConstants.EINTR) throw error
                }
                check()
            }
        }
    }

    private class Store(context: Context) : SQLiteOpenHelper(context, "mobile-draft.db", null, 1) {
        override fun onCreate(db: SQLiteDatabase) {
            db.execSQL("CREATE TABLE meta(k TEXT PRIMARY KEY,v TEXT NOT NULL)")
            db.execSQL("CREATE TABLE batches(id TEXT PRIMARY KEY,text TEXT NOT NULL)")
            db.execSQL("CREATE TABLE items(id TEXT PRIMARY KEY,batchId TEXT NOT NULL,attempt TEXT NOT NULL," +
                "name TEXT NOT NULL,mime TEXT NOT NULL DEFAULT '',state TEXT NOT NULL DEFAULT 'copying'," +
                "bytes INTEGER NOT NULL DEFAULT 0,total INTEGER NOT NULL DEFAULT -1,path TEXT NOT NULL DEFAULT '',error TEXT NOT NULL DEFAULT '')")
            db.execSQL("CREATE TABLE garbage(path TEXT PRIMARY KEY)")
            db.execSQL("CREATE TABLE abandoned(attempt TEXT PRIMARY KEY)")
        }
        override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) {
            error("未知 Android 草稿数据库版本")
        }
    }

    private fun uuid() = UUID.randomUUID().toString()
    private inline fun <T> transaction(body: () -> T): T {
        db.beginTransaction()
        try {
            val value = body()
            db.setTransactionSuccessful()
            return value
        } finally { db.endTransaction() }
    }

    private fun rows(sql: String, vararg args: String): List<JSONObject> =
        db.rawQuery(sql, arrayOf(*args)).use { c ->
            buildList {
                while (c.moveToNext()) {
                    val row = JSONObject()
                    for (i in 0 until c.columnCount) row.put(c.getColumnName(i),
                        if (c.getType(i) == Cursor.FIELD_TYPE_INTEGER) c.getLong(i) else c.getString(i))
                    add(row)
                }
            }
        }

    private fun meta(key: String, fallback: String = ""): String =
        db.compileStatement("SELECT COALESCE((SELECT v FROM meta WHERE k=?),?)").use {
            it.bindString(1,key)
            it.bindString(2,fallback)
            it.simpleQueryForString()
        }
    private fun put(key: String, value: String) = db.execSQL("INSERT OR REPLACE INTO meta(k,v) VALUES(?,?)", arrayOf(key, value))
    private fun strings(list: JSONArray) = (0 until list.length()).map { list.getString(it) }
    private fun segments() = JSONArray(meta("segments","[]"))
    private fun plain(segs: JSONArray): String = buildString {
        for (i in 0 until segs.length()) append(segs.getJSONObject(i).getString("v"))
    }

    @Synchronized fun attach(current: LinkDeskActivity) {
        activity = WeakReference(current)
        if (::db.isInitialized) return
        app = current.applicationContext
        storageAllowed = storageAccessAllowed()
        db = Store(app).writableDatabase
        root = File(app.filesDir, "share-sources")
        quotaBytes = meta("quota", quotaBytes.toString()).toLong()
        // 上次进程可能在复制、改名、提交 ready 之间退出。这些项从未交给发件箱，可以安全退回重选。
        transaction {
            db.execSQL("INSERT OR IGNORE INTO abandoned SELECT attempt FROM items WHERE state='copying'")
            db.execSQL("UPDATE items SET state='failed',bytes=0,path='',error='导入被中断，请重新选择文件' WHERE state='copying'")
        }
        copies.execute { clearAbandoned() }
    }

    // 传输和目录检查线程直接查询系统，不依赖 Activity 的上次快照或草稿数据库锁。
    @JvmStatic fun storageAccessAllowed(): Boolean =
        ::app.isInitialized && runCatching { AndroidStorage.allowed(app) }.getOrDefault(false)

    @Synchronized fun refreshStorage() {
        val allowed = storageAccessAllowed()
        if (storageAllowed != allowed) {
            storageAllowed = allowed
            changed()
        }
    }

    // 取消可以与读云端文件并行。先登记目录，再由复制线程在流关闭后清理，进程重启仍可接着做。
    private fun clearAbandoned() {
        val removed = synchronized(this) { rows("SELECT attempt FROM abandoned") }
        for (row in removed) {
            val attempt = row.getString("attempt")
            val dir = File(root,attempt)
            if (attempt.length != 36 || runCatching { UUID.fromString(attempt).toString() }.getOrNull() != attempt) continue
            dir.listFiles()?.forEach { if (it.isFile) it.delete() }
            if (!dir.exists() || dir.delete())
                synchronized(this) { db.execSQL("DELETE FROM abandoned WHERE attempt=?",arrayOf(attempt)) }
        }
    }

    @JvmStatic private external fun notifyChanged()
    private fun changed() {
        // 冷启动时 Qt 可能尚未加载 JNI。初始快照由 AppController 构造时主动读取。
        try { notifyChanged() } catch (_: UnsatisfiedLinkError) {}
    }
    @Synchronized fun report(message: String) {
        // Qt 初始化前发生的错误随首份快照显示，使用用户在 LinkDesk 中选择的语言。
        try {
            transaction {
                put("noticeId",uuid())
                put("noticeText",message)
            }
        } catch (_: android.database.sqlite.SQLiteException) {
            // 满盘时仍可通过 JNI 返回这一次提示。
            memoryNoticeId = uuid()
            memoryNoticeText = message
        }
        changed()
    }

    fun receive(uris: List<Uri>, text: String) {
        intake.execute {
            try { registerBatch(uris, text) }
            catch (_: Exception) { report("无法保存此次分享，请检查设备剩余空间") }
        }
    }

    @Synchronized private fun registerBatch(uris: List<Uri>, text: String) {
        if (uris.size > 512) { report("单次导入最多 512 个文件，请在来源应用分批选择"); return }
        if (text.toByteArray().size > 1024 * 1024) { report("分享正文超过 1 MiB，请作为文本文件分享"); return }
        if (uris.isEmpty() && text.isBlank()) { report("此次分享没有可用内容，请重新选择"); return }
        val batch = uuid()
        val tasks = mutableListOf<Triple<String,String,Uri>>()
        transaction {
            db.execSQL("INSERT INTO batches(id,text) VALUES(?,?)", arrayOf(batch,text))
            if (text.isNotEmpty()) {
                val segs = segments()
                val separator = if (plain(segs).isNotEmpty()) "\n" else ""
                segs.put(JSONObject().put("owner", batch).put("v", separator + text).put("autoSep",separator.isNotEmpty()))
                put("segments", segs.toString())
            }
            for (uri in uris) {
                val id = uuid()
                val attempt = uuid()
                val name = safeName(uri.lastPathSegment?.substringAfterLast('/') ?: "")
                db.execSQL("INSERT INTO items(id,batchId,attempt,name) VALUES(?,?,?,?)", arrayOf(id,batch,attempt,name))
                tasks.add(Triple(id, attempt, uri))
            }
            put("activation", batch)
        }
        tasks.forEach { (id, attempt, uri) -> copies.execute { importFile(id, attempt, uri) } }
        changed()
    }

    @Synchronized fun picked(retry: Boolean, uris: List<Uri>) {
        if (!retry) { if (uris.isNotEmpty()) receive(uris,""); return }
        val item = meta("pickerItem")
        put("pickerItem","")
        if (uris.isEmpty() || rows("SELECT id FROM items WHERE id=? AND state='failed'",item).isEmpty()) return
        val attempt = uuid()
        db.execSQL("UPDATE items SET attempt=?,state='copying',path='',error='',bytes=0,total=-1 WHERE id=?", arrayOf(attempt,item))
        copies.execute { importFile(item, attempt, uris.first()) }
        changed()
    }

    private fun safeName(raw: String): String {
        // 文件名按 UTF-8 字节截断，排除斜线、控制字符、特殊目录名和本程序的部分文件名。
        val clean = raw.replace(Regex("""[\p{Cc}/\\:*?"<>|]"""), "_").trim().trim('.').trim()
        var end = 0
        var size = 0
        while (end < clean.length) {
            val length = Character.charCount(clean.codePointAt(end))
            size += clean.substring(end, end + length).toByteArray().size
            if (size > 200) break
            end += length
        }
        return clean.substring(0,end).ifEmpty { "附件" }
    }

    private fun checkGrant(uri: Uri) {
        if (uri.scheme != "content" || uri.authority.isNullOrBlank()) throw IOException("仅支持系统授权的内容 URI")
        val authority = uri.authority!!.substringAfterLast('@')
        val ownAuthorities = app.packageManager.getPackageInfo(app.packageName, PackageManager.GET_PROVIDERS)
            .providers.orEmpty().flatMap { it.authority.split(';') }
        if (authority in ownAuthorities) throw SecurityException("不能导入本应用的私有来源")
        val provider = app.packageManager.resolveContentProvider(authority, 0)
        if (provider?.applicationInfo?.uid == Process.myUid()) throw SecurityException("不能导入本应用的私有来源")
        if (app.checkUriPermission(uri, Process.myPid(), Process.myUid(), Intent.FLAG_GRANT_READ_URI_PERMISSION)
            != PackageManager.PERMISSION_GRANTED) throw SecurityException("读取授权已失效")
    }

    private fun message(e: Exception) = when (e) {
        is SecurityException -> "读取授权已失效，请重新选择"
        is java.io.FileNotFoundException -> "来源文件已移除或暂时不可用，请重新选择"
        else -> e.localizedMessage?.take(220) ?: "读取文件失败，请重选或移除"
    }

    /** 只从 ContentResolver 顺序读，目录和临时文件名完全由应用生成。ready 事务晚于 fsync、同卷改名。 */
    private fun importFile(id: String, attempt: String, uri: Uri) {
        val dir = File(root, attempt)
        val part = File(dir, ".incoming")
        val cancellation = ImportCancellation()
        val signal = cancellation.signal
        var finalFile: File? = null
        var committed = false
        try {
            synchronized(this) {
                if (!active(id,attempt)) return
                running[attempt] = cancellation
            }
            checkGrant(uri)
            val resolver = app.contentResolver
            var name = safeName(uri.lastPathSegment?.substringAfterLast('/') ?: "")
            var size = -1L
            // 来源可以只实现 openFile。遇到不支持的可选元数据时仍按未知大小读取。
            val info = try {
                resolver.query(uri,arrayOf(OpenableColumns.DISPLAY_NAME,OpenableColumns.SIZE),null,null,null,signal)
            } catch (_: UnsupportedOperationException) { null }
              catch (_: IllegalArgumentException) { null }
            info?.use { c ->
                if (c.moveToFirst()) {
                    val n = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    val s = c.getColumnIndex(OpenableColumns.SIZE)
                    if (n >= 0 && !c.isNull(n)) name = safeName(c.getString(n))
                    if (s >= 0 && !c.isNull(s)) size = c.getLong(s).coerceAtLeast(-1)
                }
            }
            val mime = resolver.getType(uri).orEmpty().take(192)
            synchronized(this) {
                cancellation.check()
                db.execSQL("UPDATE items SET name=?,mime=?,total=? WHERE id=? AND attempt=?",arrayOf<Any>(name,mime,size,id,attempt))
            }
            changed()
            if (!dir.mkdirs() && !dir.isDirectory) throw IOException("无法创建私有暂存目录")
            val used = root.walkTopDown().filter { it.isFile }.sumOf { it.length() }
            fun checkSpace(written: Long, more: Long) {
                val quota = quotaBytes
                if (quota > 0 && (used > quota || written > quota-used || more > quota-used-written))
                    throw IOException("附件暂存配额不足")
                // 给草稿数据库和系统留出提交失败状态所需的空间。
                if (more > (dir.usableSpace - 4L * 1024 * 1024).coerceAtLeast(0)) throw IOException("设备存储空间不足")
            }
            if (size >= 0) checkSpace(0,size)
            var written = 0L
            var stamp = SystemClock.elapsedRealtime()
            val fd = resolver.openAssetFileDescriptor(uri,"r",signal) ?: throw IOException("来源未提供可读文件")
            fd.use { descriptor ->
                val mode = Os.fstat(descriptor.fileDescriptor).st_mode
                val waitForData = if (OsConstants.S_ISFIFO(mode) || OsConstants.S_ISSOCK(mode))
                    arrayOf(StructPollfd().apply {
                        this.fd = descriptor.fileDescriptor
                        events = OsConstants.POLLIN.toShort()
                    })
                else null
                descriptor.createInputStream().use { input ->
                    FileOutputStream(part).use { output ->
                        val buffer = ByteArray(128 * 1024)
                        while (true) {
                            // 带长度的资源在边界处由 createInputStream 直接给出 EOF；无需等底层管道关闭。
                            val atEnd = descriptor.declaredLength >= 0 && written >= descriptor.declaredLength
                            cancellation.awaitReadable(if (atEnd) null else waitForData)
                            val n = input.read(buffer)
                            if (n < 0) break
                            if (n == 0) continue
                            checkSpace(written,n.toLong())
                            output.write(buffer,0,n)
                            written += n
                            if (SystemClock.elapsedRealtime() - stamp >= 250) {
                                synchronized(this) {
                                    db.execSQL("UPDATE items SET bytes=? WHERE id=? AND attempt=?",arrayOf<Any>(written,id,attempt))
                                }
                                changed()
                                stamp = SystemClock.elapsedRealtime()
                            }
                        }
                        output.fd.sync()
                    }
                }
            }
            if (size >= 0 && size != written) throw IOException("读取字节数与来源声明不符，请重选文件")
            finalFile = File(dir,name)
            if (!part.renameTo(finalFile)) throw IOException("无法保存完整附件")
            for (directory in listOf(dir,root,app.filesDir)) {
                val directoryFd = Os.open(directory.path,OsConstants.O_RDONLY,0)
                try { Os.fsync(directoryFd) } finally { Os.close(directoryFd) }
            }
            synchronized(this) {
                cancellation.check()
                if (!active(id,attempt)) throw OperationCanceledException()
                db.execSQL("UPDATE items SET state='ready',bytes=?,total=?,path=? WHERE id=? AND attempt=?",
                    arrayOf<Any>(written,written,finalFile.absolutePath,id,attempt))
                committed = true
            }
        } catch (e: Exception) {
            // 先释放已写的字节，满盘时也有空间记录失败原因。
            part.delete()
            if (!committed) finalFile?.delete()
            synchronized(this) {
                try {
                    db.execSQL("UPDATE items SET state='failed',bytes=0,error=? WHERE id=? AND attempt=?",arrayOf(message(e),id,attempt))
                } catch (_: android.database.sqlite.SQLiteException) {
                    report("设备存储空间不足")
                }
            }
        } finally {
            synchronized(this) { running.remove(attempt) }
            if (!committed) { part.delete(); finalFile?.delete(); dir.delete() }
            changed()
        }
    }

    private fun active(id: String, attempt: String) =
        rows("SELECT id FROM items WHERE id=? AND attempt=? AND state='copying'",id,attempt).isNotEmpty()


    private fun storeSegments(segs: JSONArray) {
        // 之前批次被撤销/送出时，同批追加用的换行可能成为草稿开头。
        segs.optJSONObject(0)?.let { first ->
            if (first.optBoolean("autoSep")) {
                first.put("v",first.getString("v").removePrefix("\n"))
                first.remove("autoSep")
            }
        }
        put("segments",segs.toString())
    }

    // 用户修改正文时将新增的字符归入手写文本，保留前后未变字符的分享批次归属，取消某批不会冲掉后续编辑。
    private fun replaceBody(text: String) {
        val old = segments()
        val original = plain(old)
        if (original == text) return
        val common = minOf(original.length,text.length)
        var prefix = 0
        while (prefix < common && original[prefix] == text[prefix]) prefix++
        var suffix = 0
        while (suffix < common - prefix && original[original.lastIndex-suffix] == text[text.lastIndex-suffix]) suffix++
        val out = JSONArray()
        fun add(owner: String, value: String, autoSep: Boolean = false) {
            if (value.isEmpty()) return
            val last = out.optJSONObject(out.length()-1)
            if (last != null && last.optString("owner") == owner && !autoSep) last.put("v",last.getString("v")+value)
            else out.put(JSONObject().put("owner",owner).put("v",value).put("autoSep",autoSep))
        }
        fun copyRange(start: Int, end: Int) {
            var offset = 0
            for (i in 0 until old.length()) {
                val segment = old.getJSONObject(i)
                val value = segment.getString("v")
                val a = maxOf(start-offset,0)
                val b = minOf(end-offset,value.length)
                if (a < b) add(segment.getString("owner"),value.substring(a,b),a == 0 && segment.optBoolean("autoSep"))
                offset += value.length
            }
        }
        copyRange(0,prefix)
        add("",text.substring(prefix,text.length-suffix))
        copyRange(original.length-suffix,original.length)
        storeSegments(out)
    }

    private fun edit(args: JSONObject) {
        check(meta("pending").isEmpty()) { "草稿正在入队" }
        if (args.has("text")) {
            val actual = plain(segments())
            val seen = args.optString("seenText",actual)
            val typed = args.getString("text")
            // Android 已追加分享但 Qt 仍在处理上一个按键时，只编辑用户看见的前缀。
            if (seen != actual && actual.startsWith(seen)) {
                val unseen = actual.substring(seen.length)
                val separator = if (typed.isNotEmpty() && !unseen.startsWith("\n")) "\n" else ""
                replaceBody(typed + separator + unseen)
            } else replaceBody(typed)
        }
        for (key in arrayOf("files","recipients"))
            if (args.has(key)) put(key, JSONArray(strings(args.getJSONArray(key)).distinct()).toString())
        if (args.has("groupId")) put("groupId",args.getString("groupId"))
    }

    private fun snapshot(): JSONObject = JSONObject()
        .put("storageAllowed", storageAllowed)
        .put("storageLegacy", AndroidStorage.legacy)
        .put("text",plain(segments()))
        .put("recipients",JSONArray(meta("recipients","[]")))
        .put("groupId",meta("groupId"))
        .put("files",JSONArray(meta("files","[]")))
        .put("activation",meta("activation"))
        .put("noticeId",memoryNoticeId.ifEmpty { meta("noticeId") })
        .put("noticeText",if (memoryNoticeId.isNotEmpty()) memoryNoticeText else meta("noticeText"))
        .put("batches",JSONArray(rows("SELECT id,text FROM batches ORDER BY rowid")))
        .put("items",JSONArray(rows("SELECT id,batchId,name,mime,state,bytes,total,path,error FROM items ORDER BY rowid")))
        .put("pendingId",if (meta("pending").isEmpty()) "" else JSONObject(meta("pending")).getString("submissionId"))

    private fun removeItem(id: String) {
        val row = rows("SELECT * FROM items WHERE id=?",id).firstOrNull() ?: return
        val path = row.getString("path")
        if (path.isNotEmpty()) db.execSQL("INSERT OR IGNORE INTO garbage(path) VALUES(?)", arrayOf(path))
        val attempt = row.getString("attempt")
        if (row.getString("state") != "ready") {
            db.execSQL("INSERT OR IGNORE INTO abandoned(attempt) VALUES(?)",arrayOf(attempt))
            copies.execute { clearAbandoned() }
        }
        val cancel = running[attempt]
        // Binder 的取消回调可能阻塞，脱离数据库锁；active() 同时拦住已撤销项的最终提交。
        if (cancel != null) {
            cancel.cancelled = true
            cancellations.execute { cancel.signal.cancel() }
        }
        db.execSQL("DELETE FROM items WHERE id=?",arrayOf(id))
    }

    private fun cancelBatch(id: String) {
        for (row in rows("SELECT id FROM items WHERE batchId=?",id)) removeItem(row.getString("id"))
        db.execSQL("DELETE FROM batches WHERE id=?",arrayOf(id))
        val old = segments()
        val updated = JSONArray()
        for (i in 0 until old.length()) {
            val seg = old.getJSONObject(i)
            if (seg.getString("owner") != id) updated.put(seg)
        }
        storeSegments(updated)
    }

    /** 固定本次正文、附件和收件人。应用在引擎事务后崩溃时，可用同一 submissionId 对账。 */
    private fun begin(textAsFile: Boolean, seenBatch: String): JSONObject {
        val existing = meta("pending")
        if (existing.isNotEmpty()) return JSONObject(existing)
        require(meta("activation") == seenBatch) { "刚收到新的分享，请核对草稿后再发送" }
        val draft = snapshot()
        val itemRows = rows("SELECT id,path,state FROM items ORDER BY rowid")
        require(itemRows.all { it.getString("state") == "ready" }) { "请等待导入完成，或重选、移除未就绪附件" }
        val local = strings(draft.getJSONArray("files"))
        val files = local + itemRows.map { it.getString("path") }
        val text = draft.getString("text")
        require(files.size + (if (textAsFile && text.isNotEmpty()) 1 else 0) <= 64) { "每条消息最多包含 64 个附件，请分批发送" }
        require(draft.getJSONArray("recipients").length() > 0) { "请先选择收件人" }
        require(files.isNotEmpty() || text.isNotBlank()) { "请填写正文或选择附件" }
        val submission = uuid()
        // 先给已提交的文本片段标记归属；引擎执行时新到的分享不带此标记，完成后仍留在草稿。
        val segs = segments()
        for (i in 0 until segs.length()) segs.getJSONObject(i).put("submission",submission)
        put("segments",segs.toString())
        val pending = JSONObject().put("submissionId",submission).put("text",text).put("files",JSONArray(files))
            .put("recipients",draft.getJSONArray("recipients")).put("textAsFile",textAsFile)
            .put("itemIds",JSONArray(itemRows.map { it.getString("id") }))
            .put("batchIds",JSONArray(rows("SELECT id FROM batches").map { it.getString("id") }))
        put("pending",pending.toString())
        return pending
    }

    private fun finish(id: String, success: Boolean) {
        val raw = meta("pending")
        if (raw.isEmpty()) return
        val pending = JSONObject(raw)
        require(pending.getString("submissionId") == id)
        if (success) {
            strings(pending.getJSONArray("itemIds")).forEach { removeItem(it) }
            strings(pending.getJSONArray("batchIds")).forEach {
                db.execSQL("DELETE FROM batches WHERE id=?", arrayOf(it))
            }
            put("files","[]")
        }
        val old = segments()
        val kept = JSONArray()
        for (i in 0 until old.length()) {
            val seg = old.getJSONObject(i)
            if (seg.optString("submission") == id) {
                if (success) continue
                seg.remove("submission")
            }
            kept.put(seg)
        }
        storeSegments(kept)
        put("pending","")
    }

    @JvmStatic @Synchronized fun dispatch(action: String, payload: String): String {
        try {
            val args = JSONObject(payload)
            if (action == "snapshot") return JSONObject().put("ok",true).put("value",snapshot()).toString()
            if (action == "requestStoragePermission") {
                val current = activity.get() ?: error("无法打开存储权限设置")
                current.runOnUiThread {
                    try { AndroidStorage.request(current) }
                    catch (_: Exception) { report("无法打开存储权限设置") }
                }
                return JSONObject().put("ok", true).toString()
            }
            if (action == "viewStorageFile") {
                AndroidStorage.view(app, args.getString("path"))
                return JSONObject().put("ok", true).toString()
            }
            if (action == "listStorageFolders" || action == "validateStorageFolder" || action == "openStorageFolder") {
                val path = args.optString("path")
                val result = when (action) {
                    "listStorageFolders" -> AndroidStorage.list(app, path)
                    "openStorageFolder" -> JSONObject().put("opened", AndroidStorage.open(app, path))
                    else -> {
                        AndroidStorage.validate(app, path)
                        JSONObject()
                    }
                }
                return JSONObject().put("ok", true).put("value", result).toString()
            }
            if (action == "shareFile") {
                val current = activity.get() ?: error("无法打开系统分享菜单")
                val file = File(args.getString("path"))
                if (!file.isFile) error("文件已移动或删除")
                current.runOnUiThread {
                    try { current.shareFile(file) }
                    catch (_: Exception) { report("无法打开系统分享菜单") }
                }
                return JSONObject().put("ok",true).toString()
            }
            if (action == "garbage") {
                val paths = rows("SELECT path FROM garbage WHERE path>? ORDER BY path LIMIT 4",args.optString("after"))
                val page = JSONObject().put("paths",JSONArray(paths.map { it.getString("path") }))
                return JSONObject().put("ok",true).put("value",page).toString()
            }
            var value = JSONObject()
            val needsRefresh = action !in setOf("setQuota","ackGarbage","ackNotice")
            transaction {
                when (action) {
                    "edit" -> edit(args)
                    "remove" -> { check(meta("pending").isEmpty()) { "草稿正在入队" }; removeItem(args.getString("id")) }
                    "cancel" -> { check(meta("pending").isEmpty()) { "草稿正在入队" }; cancelBatch(args.getString("id")) }
                    "pick", "retry" -> {
                        val current = activity.get() ?: error("系统文件选择器暂不可用")
                        val retry = action == "retry"
                        if (retry) {
                            val id=args.getString("id")
                            require(rows("SELECT id FROM items WHERE id=? AND state='failed'",id).isNotEmpty()) { "请选择需要重选的附件" }
                            put("pickerItem",id)
                        }
                        current.runOnUiThread {
                            try { current.chooseDocuments(retry) }
                            catch (_: Exception) { report("无法打开系统文件选择器") }
                        }
                    }
                    "begin" -> value = begin(args.optBoolean("textAsFile"),args.optString("seenBatch"))
                    "finish" -> finish(args.getString("submissionId"),args.getBoolean("success"))
                    "setQuota" -> {
                        val bytes = args.getLong("bytes")
                        if (bytes != quotaBytes) { put("quota",bytes.toString()); quotaBytes = bytes }
                    }
                    "ackNotice" -> {
                        val id = args.getString("id")
                        if (id == memoryNoticeId) {
                            memoryNoticeId = ""
                            memoryNoticeText = ""
                        } else if (id == meta("noticeId")) {
                            put("noticeId","")
                            put("noticeText","")
                        }
                    }
                    "ackGarbage" -> for (path in strings(args.getJSONArray("paths")))
                        db.execSQL("DELETE FROM garbage WHERE path=?",arrayOf(path))
                    else -> error("未知草稿操作")
                }
            }
            if (needsRefresh) changed()
            return JSONObject().put("ok",true).put("value",value).toString()
        } catch (e: Exception) {
            return JSONObject().put("ok",false).put("error",e.localizedMessage ?: "草稿操作失败").toString()
        }
    }
}
