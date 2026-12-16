package org.linkdesk.app

import android.content.ContentProvider
import android.content.ContentValues
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import android.webkit.MimeTypeMap
import java.io.File

/** 可移动卷上的附件按单个 URI 临时只读授权，不把 / 或 /storage 配置成 FileProvider 共享根。 */
class VolumeFileProvider : ContentProvider() {
    override fun onCreate() = true

    private fun file(uri: Uri): File {
        val path = uri.pathSegments.singleOrNull() ?: throw SecurityException()
        return AndroidStorage.checkedFile(requireNotNull(context), File(path))
    }

    // MIME 查询可以发生在系统还没有向目标应用授予读取权限时，只根据 URI 的扩展名推断。
    override fun getType(uri: Uri): String {
        val extension = uri.lastPathSegment.orEmpty().substringAfterLast('.', "").lowercase()
        return MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension) ?: "application/octet-stream"
    }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        if (mode != "r") throw SecurityException()
        return ParcelFileDescriptor.open(file(uri), ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun query(uri: Uri, projection: Array<out String>?, selection: String?, selectionArgs: Array<out String>?,
                       sortOrder: String?): MatrixCursor {
        val target = file(uri)
        val values = mapOf(OpenableColumns.DISPLAY_NAME to target.name, OpenableColumns.SIZE to target.length())
        val columns = projection?.filter { it in values } ?: values.keys.toList()
        return MatrixCursor(columns.toTypedArray(), 1).apply { addRow(columns.map { values[it] }) }
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = throw UnsupportedOperationException()
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?): Int =
        throw UnsupportedOperationException()
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int =
        throw UnsupportedOperationException()
}
