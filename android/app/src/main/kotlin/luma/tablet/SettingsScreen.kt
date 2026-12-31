package luma.tablet

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import luma.link.*

private const val NEWEST = "https://github.com/Ambatuenjoyer/Luma/releases/download/nightly/Luma-Tablet.apk"

private fun Context.go(intent: Intent) = runCatching { startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }.isSuccess

@Composable
fun SettingsScreen(hub: Hub) {
    val context = LocalContext.current
    var sure by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxSize().verticalScroll(rememberScrollState()), Arrangement.spacedBy(16.dp)) {
        Column(Modifier.weight(1f), Arrangement.spacedBy(16.dp)) {
            Card(Modifier.fillMaxWidth(), "PC") {
                val p = hub.pairing
                if (p != null) {
                    Words(p.name ?: "PC", 20.sp)
                    Words(p.address, 14.sp, Soft)
                    Spacer(Modifier.height(10.dp))
                    Words(condition(hub, ticking(1000)), 15.sp, Soft, lines = 2)
                    val names = listOf("apps" to "games and programs", "media" to "media", "audio" to "sound", "lighting" to "lights", "display" to "displays", "scripts" to "scripts")
                    Words("May control: " + names.filter { it.first in p.scopes }.joinToString { it.second }.ifEmpty { "nothing, only look" }, 14.sp, Soft, Modifier.padding(top = 6.dp), lines = 3)
                    if (p.mac == null) Words("Waking the PC works once it was connected.", 14.sp, Soft, Modifier.padding(top = 6.dp))
                    Spacer(Modifier.height(16.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Push("Wake", icon = "power", on = hub.seen.status != Status.Online && p.mac != null) { hub.wakePc() }
                        Push(if (sure) "Really unpair" else "Unpair", icon = "x") { if (sure) hub.forget() else sure = true }
                    }
                }
            }
            Card(Modifier.fillMaxWidth(), "Tablet") {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Push("Choose the home screen", Modifier.fillMaxWidth(), "home") { context.go(Intent(Settings.ACTION_HOME_SETTINGS)) }
                    Push("Android settings", Modifier.fillMaxWidth(), "settings") { context.go(Intent(Settings.ACTION_SETTINGS)) }
                    Push("Get the newest version", Modifier.fillMaxWidth(), "refresh") { if (!context.go(Intent(Intent.ACTION_VIEW, Uri.parse(NEWEST)))) hub.note = Note("There is no browser on this tablet", false) }
                }
                Words("Luma ${BuildConfig.VERSION_NAME}", 13.sp, Faint, Modifier.padding(top = 14.dp))
            }
        }
        Card(Modifier.weight(1f), "Screen") {
            val o = hub.options
            Words("Dim when nobody touches it", 16.sp)
            Words("Later only a clock is left. A small shift every minute protects the screen from burn-in.", 14.sp, Soft, lines = 3)
            Choice(listOf(1 to "1 min", 5 to "5 min", 15 to "15 min", 0 to "Never"), o.dim, Modifier.padding(vertical = 10.dp)) { hub.save(o.copy(dim = it)) }
            Spacer(Modifier.height(14.dp))
            Words("Stay on while charging", 16.sp)
            Words("On battery the tablet turns itself off as set in Android.", 14.sp, Soft, lines = 2)
            Choice(listOf(true to "Yes", false to "No"), o.awake, Modifier.padding(vertical = 10.dp)) { hub.save(o.copy(awake = it)) }
            Spacer(Modifier.height(14.dp))
            Words("Pictures of games", 16.sp)
            Words("Loaded from Steam, which thereby sees which games are asked for.", 14.sp, Soft, lines = 2)
            Choice(listOf(true to "Yes", false to "No"), o.covers, Modifier.padding(vertical = 10.dp)) { hub.save(o.copy(covers = it)) }
        }
    }
}

private class TabletApp(val name: String, val component: ComponentName, val icon: ImageBitmap)

private fun installed(context: Context): List<TabletApp> {
    val packages = context.packageManager
    return packages.queryIntentActivities(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0)
        .filter { it.activityInfo.packageName != context.packageName }.map {
            val drawable = it.loadIcon(packages)
            val bitmap = android.graphics.Bitmap.createBitmap(144, 144, android.graphics.Bitmap.Config.ARGB_8888)
            drawable.setBounds(0, 0, 144, 144); drawable.draw(android.graphics.Canvas(bitmap))
            TabletApp(it.loadLabel(packages).toString(), ComponentName(it.activityInfo.packageName, it.activityInfo.name), bitmap.asImageBitmap())
        }.sortedBy { it.name.lowercase() }
}

/** The tablet's own apps. As the home screen Luma is the only way to them. */
@Composable
fun TabletApps() {
    val context = LocalContext.current
    val apps by produceState<List<TabletApp>>(emptyList()) { value = withContext(Dispatchers.IO) { installed(context) } }
    Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        Words("Apps on this tablet", 22.sp, modifier = Modifier.padding(6.dp, 10.dp))
        LazyVerticalGrid(GridCells.Adaptive(130.dp), Modifier.weight(1f)) {
            items(apps, { it.component.flattenToString() }) { app ->
                Column(Modifier.touch(label = app.name, hold = {
                    context.go(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", app.component.packageName, null)))
                }) { context.go(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setComponent(app.component)) }.padding(12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                    Image(app.icon, null, Modifier.size(60.dp))
                    Spacer(Modifier.height(10.dp))
                    Words(app.name, 14.sp, align = TextAlign.Center)
                }
            }
        }
    }
}

@Composable
fun PairScreen(hub: Hub) = Box(Modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()), Alignment.Center) {
    val scope = rememberCoroutineScope()
    var found by remember { mutableStateOf<List<String>?>(null) }
    var address by remember { mutableStateOf("") }
    var code by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var problem by remember { mutableStateOf<String?>(null) }
    var round by remember { mutableIntStateOf(0) }
    LaunchedEffect(round) {
        found = null
        found = scan(withContext(Dispatchers.IO) { ownAddresses() }.flatMap(::near).distinct())
        if (address.isEmpty()) address = found!!.firstOrNull() ?: ""
    }
    fun go() {
        if (busy || cleanCode(code).length != 12 || address.isBlank()) return
        busy = true; problem = null
        scope.launch {
            try { hub.pairWith(address, code) } catch (e: LinkError) { problem = if (e.code == "unreachable") "No answer at this address. Is network access on in Luma Devices, and the tablet in the same network?" else words(e.code) }
            busy = false
        }
    }
    Card(Modifier.width(620.dp).padding(vertical = 20.dp), pad = 32.dp) {
        Words("Connect to your PC", 28.sp)
        Spacer(Modifier.height(10.dp))
        Words("On the PC, search for \"Luma Devices\". Turn on network access, press \"Pair a device\" and type the code here.", 16.sp, Soft, lines = 3)
        Spacer(Modifier.height(24.dp))
        Field(code, "Code, such as 7K3M-Q2ZD-81VX", Modifier.fillMaxWidth(), KeyboardOptions(KeyboardCapitalization.Characters, false, KeyboardType.Password, ImeAction.Go), ::go) { code = it.take(20) }
        Spacer(Modifier.height(12.dp))
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
            Field(address, "Address of the PC", Modifier.weight(1f), KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go), ::go) { address = it.trim().take(64) }
            Round("refresh", "Search again", on = found != null) { round++ }
        }
        Spacer(Modifier.height(8.dp))
        val list = found
        Words(when { list == null -> "Looking for your PC"; list.isEmpty() -> "No PC found. Its address is shown in Luma Devices."; list.size == 1 -> "Found at ${list[0]}"; else -> "Found: ${list.joinToString()}" }, 14.sp, Soft, lines = 2)
        if (problem != null) Words(problem!!, 15.sp, Bad, Modifier.padding(top = 14.dp), lines = 3)
        Spacer(Modifier.height(24.dp))
        Push(if (busy) "Connecting" else "Connect", Modifier.fillMaxWidth(), strong = true, on = !busy && cleanCode(code).length == 12 && address.isNotBlank(), act = ::go)
    }
}
