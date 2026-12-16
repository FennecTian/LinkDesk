package org.linkdesk.app

import android.content.ClipData
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import org.qtproject.qt.android.bindings.QtActivity
import java.io.File

/** QtActivity 保留 Qt 启动和权限分派；系统分享只进入本机草稿。 */
class LinkDeskActivity : QtActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        MobileDraft.attach(this)
        super.onCreate(savedInstanceState)
        // 旋转与系统恢复使用已提交的批次，历史任务里的启动 Intent 也可能仍带原分享。
        if (savedInstanceState == null && intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY == 0)
            receive(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        MobileDraft.attach(this)
        receive(intent)
    }

    override fun onResume() {
        super.onResume()
        MobileDraft.refreshStorage()
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        if (requestCode == AndroidStorage.REQUEST)
            MobileDraft.refreshStorage()
        else
            super.onRequestPermissionsResult(requestCode, permissions, grantResults)
    }

    private fun receive(incoming: Intent) {
        if (incoming.action != Intent.ACTION_SEND && incoming.action != Intent.ACTION_SEND_MULTIPLE) return
        try {
            val uris = linkedSetOf<Uri>()
            @Suppress("DEPRECATION")
            if (incoming.action == Intent.ACTION_SEND_MULTIPLE)
                incoming.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM)?.let { uris.addAll(it.filterNotNull()) }
            else
                incoming.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)?.let { uris.add(it) }
            incoming.clipData?.let { clip ->
                for (i in 0 until clip.itemCount) clip.getItemAt(i).uri?.let { uris.add(it) }
            }
            val explicitText = incoming.getCharSequenceExtra(Intent.EXTRA_TEXT)?.toString().orEmpty()
            MobileDraft.receive(uris.toList(), explicitText)
        } catch (e: Exception) {
            MobileDraft.report("无法读取此次分享，请重新选择")
        }
    }

    // 仅向用户选中的应用临时授予单个附件的读取权限。
    fun shareFile(file: File) {
        val uri = AndroidStorage.fileUri(this, file)
        val send = Intent(Intent.ACTION_SEND).apply {
            type = contentResolver.getType(uri) ?: "application/octet-stream"
            putExtra(Intent.EXTRA_STREAM, uri)
            clipData = ClipData.newUri(contentResolver, file.name, uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        // LinkDesk 的接收入口拒绝自身提供的 URI。
        startActivity(Intent.createChooser(send, null).apply {
            putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS, arrayOf(componentName))
        })
    }

    fun chooseDocuments(retry: Boolean) {
        val picker = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, !retry)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        startActivityForResult(picker, if (retry) 4052 else 4051)
    }

    @Deprecated("QtActivity uses onActivityResult to forward results to Qt")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        if (requestCode != 4051 && requestCode != 4052) {
            super.onActivityResult(requestCode, resultCode, data)
            return
        }
        val uris = linkedSetOf<Uri>()
        if (resultCode == RESULT_OK && data != null) {
            data.data?.let { uris.add(it) }
            data.clipData?.let { clip ->
                for (i in 0 until clip.itemCount) clip.getItemAt(i).uri?.let { uris.add(it) }
            }
        }
        MobileDraft.picked(requestCode == 4052, uris.toList())
    }
}
