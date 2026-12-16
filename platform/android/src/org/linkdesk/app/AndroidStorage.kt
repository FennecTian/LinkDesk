package org.linkdesk.app

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.storage.StorageManager
import android.provider.DocumentsContract
import android.provider.Settings
import androidx.core.content.FileProvider
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** 收件引擎需要能按路径创建暂存文件、续写和重命名。只允许系统报告的本机共享存储卷。 */
object AndroidStorage {
    const val REQUEST = 4053
    val legacy = Build.VERSION.SDK_INT < Build.VERSION_CODES.R
    private val permissions = arrayOf(Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE)

    fun allowed(context: Context): Boolean = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
        Environment.isExternalStorageManager()
    else permissions.all { context.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    // 仅由设置页按钮调用。特殊权限页没有可靠的 resultCode，回到前台后重新查询。
    fun request(activity: Activity) {
        val uri = Uri.fromParts("package", activity.packageName, null)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                activity.startActivity(Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, uri))
            } catch (_: Exception) {
                activity.startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
            }
        } else {
            val prefs = activity.getSharedPreferences("storage", Context.MODE_PRIVATE)
            val denied = permissions.filter { activity.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
            if (prefs.getBoolean("requested", false) && denied.none { activity.shouldShowRequestPermissionRationale(it) }) {
                activity.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, uri))
            } else {
                prefs.edit().putBoolean("requested", true).apply()
                activity.requestPermissions(permissions, REQUEST)
            }
        }
    }

    private data class Volume(val root: File, val id: String, val label: String)
    @Suppress("DEPRECATION")
    private fun volumes(context: Context): List<Volume> {
        check(allowed(context)) { "请先在本机设置中授权访问外部存储" }
        return context.getSystemService(StorageManager::class.java).storageVolumes.mapNotNull { volume ->
            if (volume.state != Environment.MEDIA_MOUNTED) return@mapNotNull null
            val root = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) volume.directory
                else if (volume.isPrimary) Environment.getExternalStorageDirectory() else null
            val id = if (volume.isPrimary) "primary" else volume.uuid
            if (root == null || id == null || !root.isDirectory) null
            else Volume(root.canonicalFile, id, volume.getDescription(context))
        }
    }

    private fun volumeFor(volumes: List<Volume>, folder: File): Volume {
        val volume = volumes.firstOrNull { folder == it.root || folder.path.startsWith(it.root.path + "/") }
        check(volume != null && folder.canonicalFile == folder) { "请选择本机共享存储中的文件夹" }
        val relative = folder.relativeTo(volume.root).invariantSeparatorsPath
        check(!relative.equals("Android/data", true) && !relative.startsWith("Android/data/", true)
            && !relative.equals("Android/obb", true) && !relative.startsWith("Android/obb/", true)) {
            "请选择本机共享存储中的文件夹"
        }
        return volume
    }

    fun list(context: Context, path: String): JSONObject {
        val volumes = volumes(context)
        check(volumes.isNotEmpty()) { "没有可用的外部存储" }
        val result = JSONObject()
        val entries = JSONArray()
        result.put("folders", entries)
        fun add(file: File, name: String) {
            entries.put(JSONObject().put("path", file.path).put("name", name))
        }
        if (path.isEmpty()) {
            for (volume in volumes) add(volume.root, volume.label)
            return result
        }
        val folder = File(path)
        val volume = volumeFor(volumes, folder)
        val children = folder.listFiles() ?: error("无法读取外部目录，请检查授权和存储设备")
        val android = folder == File(volume.root, "Android")
        for (child in children.sortedBy { it.name.lowercase() }) {
            if (android && (child.name.equals("data", true) || child.name.equals("obb", true))) continue
            if (child.isDirectory && child.canRead() && child.canonicalFile == child) add(child, child.name)
        }
        return result.put("path", folder.path).put("parent", if (folder == volume.root) "" else folder.parent)
    }

    fun validate(context: Context, path: String) {
        val folder = File(path)
        volumeFor(volumes(context), folder)
        // 新建时也只允许指定已存在父目录下的一级子目录。
        val existing = if (folder.exists()) folder else folder.parentFile
        check(existing != null && existing.isDirectory && existing.canWrite()) { "收件目录无法写入" }
    }

    fun checkedFile(context: Context, file: File): File {
        volumeFor(volumes(context), file)
        check(file.isFile && file.canRead()) { "文件已移动或删除" }
        return file
    }

    fun fileUri(context: Context, file: File): Uri {
        return try {
            FileProvider.getUriForFile(context, "${context.packageName}.qtprovider", file)
        } catch (_: IllegalArgumentException) {
            val shared = checkedFile(context, file)
            Uri.Builder().scheme("content").authority("${context.packageName}.volume")
                .appendPath(shared.path).build()
        }
    }

    fun view(context: Context, path: String) {
        val uri = fileUri(context, checkedFile(context, File(path)))
        val type = context.contentResolver.getType(uri) ?: "application/octet-stream"
        try {
            context.startActivity(Intent(Intent.ACTION_VIEW).setDataAndType(uri, type)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_GRANT_READ_URI_PERMISSION))
        } catch (_: Exception) {
            error("无法打开文件")
        }
    }

    // 系统“文件”和第三方文件管理器注册的目录 MIME 可能不同。只传目录标识，不授予整棵目录树的权限。
    @Suppress("DEPRECATION")
    fun open(context: Context, path: String): Boolean {
        val folder = File(path)
        val volume = volumeFor(volumes(context), folder)
        check(folder.isDirectory && folder.canRead()) { "无法读取外部目录，请检查授权和存储设备" }
        val id = volume.id + ":" + folder.relativeTo(volume.root).invariantSeparatorsPath
        val uri = DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", id)
        val types = listOf(DocumentsContract.Document.MIME_TYPE_DIR, "resource/folder", "inode/directory")
        // 系统文件管理器会复用同一 URI 的页面，即使用户已浏览到别处。
        // 每次用单独的临时窗口定位，保留原窗口，避免在最近任务中反复添加同一目录。
        val flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NEW_DOCUMENT or
            Intent.FLAG_ACTIVITY_MULTIPLE_TASK or Intent.FLAG_ACTIVITY_EXCLUDE_FROM_RECENTS
        val choices = types.map { Intent(Intent.ACTION_VIEW).setDataAndType(uri, it).addFlags(flags) }.filter {
            context.packageManager.queryIntentActivities(it, PackageManager.MATCH_DEFAULT_ONLY).isNotEmpty()
        }
        if (choices.isEmpty()) return false
        return try {
            val view = if (choices.size == 1) choices.first() else Intent.createChooser(choices.first(), null)
                .putExtra(Intent.EXTRA_INITIAL_INTENTS, choices.drop(1).toTypedArray())
            context.startActivity(view.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            true
        } catch (_: Exception) {
            false
        }
    }
}
