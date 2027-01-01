package luma.tablet

import android.Manifest
import android.annotation.SuppressLint
import android.app.*
import android.content.*
import android.content.pm.PackageManager
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import luma.link.LinkError
import java.net.NetworkInterface
import kotlin.coroutines.resume

// Luma Server can manage this tablet through Android's wireless debugging. Its port changes with every start, so
// this app looks it up in the tablet's own announcements and tells the server. The server gives the app the right to
// switch wireless debugging on again after a restart. The app uses that right for nothing else.

private const val SWITCH = "adb_wifi_enabled"
const val DOOR = "_adb-tls-connect._tcp"
const val PAIRING_DOOR = "_adb-tls-pairing._tcp"
private const val CHANNEL = "manage"
private const val CODE = "code"

val canBeManaged get() = Build.VERSION.SDK_INT >= 30

/** False while the server has not given the right yet. */
fun Context.debugging(on: Boolean): Boolean = checkSelfPermission(Manifest.permission.WRITE_SECURE_SETTINGS) == PackageManager.PERMISSION_GRANTED &&
    runCatching { Settings.Global.putInt(contentResolver, SWITCH, if (on) 1 else 0) }.getOrDefault(false)

/** The port on which this tablet itself offers [type]. Others in the network may offer it as well. */
@Suppress("DEPRECATION") // What replaces it needs Android 14.
suspend fun Context.door(type: String, patience: Long): Int? {
    val nsd = getSystemService(Context.NSD_SERVICE) as? NsdManager ?: return null
    val found = Channel<NsdServiceInfo>(Channel.UNLIMITED)
    val listener = object : NsdManager.DiscoveryListener {
        override fun onServiceFound(info: NsdServiceInfo) { found.trySend(info) }
        override fun onServiceLost(info: NsdServiceInfo) {}
        override fun onDiscoveryStarted(type: String) {}
        override fun onDiscoveryStopped(type: String) {}
        override fun onStartDiscoveryFailed(type: String, error: Int) { found.close() }
        override fun onStopDiscoveryFailed(type: String, error: Int) {}
    }
    if (runCatching { nsd.discoverServices(type, NsdManager.PROTOCOL_DNS_SD, listener) }.isFailure) return null
    try {
        return withTimeoutOrNull(patience) {
            // Android looks up one at a time.
            for (one in found) {
                val seen = withTimeoutOrNull(4000) {
                    suspendCancellableCoroutine<NsdServiceInfo?> { next ->
                        nsd.resolveService(one, object : NsdManager.ResolveListener {
                            override fun onServiceResolved(info: NsdServiceInfo) { if (next.isActive) next.resume(info) }
                            override fun onResolveFailed(info: NsdServiceInfo, error: Int) { if (next.isActive) next.resume(null) }
                        })
                    }
                }
                val host = seen?.host?.address ?: continue
                val own = withContext(Dispatchers.IO) { runCatching { NetworkInterface.getNetworkInterfaces().toList().flatMap { it.inetAddresses.toList() } }.getOrDefault(emptyList()) }
                if (own.any { it.address.contentEquals(host) }) return@withTimeoutOrNull seen.port
            }
            null
        }
    } finally { runCatching { nsd.stopServiceDiscovery(listener) } }
}

/** What the apps with an icon are called. The server only sees their technical names. */
fun Context.appNames(): Map<String, String> = packageManager.queryIntentActivities(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0)
    .associate { it.activityInfo.packageName to it.loadLabel(packageManager).toString() }

/** Asks for the six digits in a notification: Android takes them back as soon as somebody leaves its own page. */
@SuppressLint("MissingPermission") // Without it nothing appears, and the page in Settings says so.
fun Context.askForCode(text: String = "Tap Pair device with pairing code, then type the six digits here.") {
    val all = getSystemService(NotificationManager::class.java)
    all.createNotificationChannel(NotificationChannel(CHANNEL, "Setting up Luma Server", NotificationManager.IMPORTANCE_HIGH))
    val reply = PendingIntent.getBroadcast(this, 1, Intent(this, CodeReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
    all.notify(1, Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.mark).setContentTitle("Code for Luma Server").setContentText(text).setStyle(Notification.BigTextStyle().bigText(text))
        .addAction(Notification.Action.Builder(null, "Type the code", reply).addRemoteInput(RemoteInput.Builder(CODE).setLabel("Six digits").build()).build()).build())
}

fun Context.sayManaged(text: String?) {
    val all = getSystemService(NotificationManager::class.java)
    if (text == null) return all.cancel(1)
    all.notify(1, Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.mark).setContentTitle("Luma Server").setContentText(text).setTimeoutAfter(15_000).build())
}

/** The digits, typed into the notification while Android still shows them. */
class CodeReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val code = RemoteInput.getResultsFromIntent(intent)?.getCharSequence(CODE)?.filter { it in '0'..'9' }?.toString() ?: return
        val hub = (context.applicationContext as App).hub
        val wait = goAsync()
        val work = hub.typed(code)
        // Android gives a receiver ten seconds. The work itself may take a little longer.
        CoroutineScope(Dispatchers.Default).launch { try { withTimeoutOrNull(8_000) { work.join() } } finally { wait.finish() } }
    }
}

/** After a restart, before anybody has touched the tablet. */
class StartReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED) return
        val hub = (context.applicationContext as App).hub
        if (!hub.managed) return
        val wait = goAsync()
        CoroutineScope(Dispatchers.Main).launch {
            // Wi-Fi may still be on its way.
            try { withTimeoutOrNull(50_000) { while (!hub.comeBack()) delay(4_000) } } finally { wait.finish() }
        }
    }
}

@Composable
fun ManagedCard(hub: Hub, modifier: Modifier = Modifier) = Card(modifier, "Luma Server") {
    val context = LocalContext.current
    fun open() { runCatching { context.startActivity(Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        .putExtra(":settings:fragment_args_key", "toggle_adb_wireless").putExtra(":settings:show_fragment_args", android.os.Bundle().apply { putString(":settings:fragment_args_key", "toggle_adb_wireless") })) } }
    val permit = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { yes ->
        if (yes) { context.askForCode(); open() } else hub.note = Note("Luma needs notifications for this: you type the code into one.", false)
    }
    fun go() { if (Build.VERSION.SDK_INT >= 33) permit.launch(Manifest.permission.POST_NOTIFICATIONS) else { context.askForCode(); open() } }
    when {
        !canBeManaged -> Words("Managing this tablet from the PC needs Android 11 or later.", 14.sp, Soft, lines = 2)
        hub.managed -> {
            Words(if (hub.reached) "Manages this tablet" else "Is not connected to this tablet right now", 16.sp)
            Words(if (hub.reached) "Apps and settings are on the PC, under Analytics server." else "Luma tries again every minute while it is on the screen.", 14.sp, Soft, Modifier.padding(top = 4.dp), lines = 2)
            Spacer(Modifier.height(14.dp))
            Push("Stop managing", icon = "x") { hub.unmanage() }
        }
        hub.inviting -> {
            Words("1.  Turn on Wireless debugging. Allow it always on this network.", 14.sp, lines = 2)
            Words("2.  Tap Wireless debugging, then Pair device with pairing code.", 14.sp, modifier = Modifier.padding(top = 8.dp), lines = 2)
            Words("3.  Type the six digits into Luma's notification. Leave Android's page open meanwhile.", 14.sp, modifier = Modifier.padding(top = 8.dp), lines = 2)
            Spacer(Modifier.height(14.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Push("Open Android's page", icon = "settings", strong = true) { go() }
                Push("Cancel") { hub.inviting = false; context.sayManaged(null) }
            }
        }
        else -> {
            Words("Let Luma Server manage this tablet", 16.sp)
            Words("Then your PC can install apps here, switch them off and change settings. Android's wireless debugging stays on for that.", 14.sp, Soft, Modifier.padding(top = 4.dp), lines = 3)
            Spacer(Modifier.height(14.dp))
            Push(if (hub.trying) "One moment" else "Set it up", icon = "server", on = !hub.trying) { hub.manage() }
        }
    }
}
