package luma.link

import kotlinx.coroutines.*
import java.net.*

/** The packet network cards listen for while the PC sleeps: six times FF, then the address sixteen times. */
fun magicPacket(mac: String): ByteArray {
    val card = mac.filter { it.isLetterOrDigit() }.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    require(card.size == 6) { "not a hardware address" }
    return ByteArray(6) { -1 } + ByteArray(96) { card[it % 6] }
}

/** Sends it straight into the home network. Nothing on the PC has to run. No answer exists, so this cannot tell if it helped. */
suspend fun wake(mac: String, broadcast: String?) = withContext(Dispatchers.IO) {
    val packet = magicPacket(mac)
    val targets = listOfNotNull(broadcast, "255.255.255.255").distinct()
    var sent = 0
    DatagramSocket().use { socket ->
        socket.broadcast = true
        repeat(3) {
            for (target in targets) for (port in intArrayOf(9, 7)) {
                if (runCatching { socket.send(DatagramPacket(packet, packet.size, InetAddress.getByName(target), port)) }.isSuccess) sent++
            }
            delay(150)
        }
    }
    if (sent == 0) throw LinkError("no_network")
}

/** The 254 addresses around this one. Home networks are rarely larger, and larger ones have the address field. */
fun near(address: String): List<String> {
    val start = address.substringBefore(':').substringBeforeLast('.', "")
    return if (start.count { it == '.' } == 2) (1..254).map { "$start.$it" } else emptyList()
}

/** Private IPv4 addresses of this device. */
fun ownAddresses(): List<String> = runCatching {
    NetworkInterface.getNetworkInterfaces().toList().filter { it.isUp && !it.isLoopback }
        .flatMap { it.inetAddresses.toList() }.filter { it is Inet4Address && it.isSiteLocalAddress }.map { it.hostAddress!! }
}.getOrDefault(emptyList())

/** Which of these have something listening on Core's port. Pairing or the pin then decides whether it is Core. */
suspend fun scan(addresses: List<String>, port: Int = PORT): List<String> = coroutineScope {
    val few = Dispatchers.IO.limitedParallelism(48)
    addresses.map { address ->
        async(few) {
            address.takeIf { runCatching { Socket().use { it.connect(InetSocketAddress(address, port), 400) } }.isSuccess }
        }
    }.awaitAll().filterNotNull()
}
