package luma.link

import kotlinx.serialization.json.*

// Core adds fields over time and answers null for what Windows does not tell.
// So everything is read as "maybe there", and nothing is made up in between.
operator fun JsonElement?.get(key: String): JsonElement? = (this as? JsonObject)?.let { it[key] }.takeIf { it !is JsonNull }
val JsonElement?.text: String? get() = (this as? JsonPrimitive)?.takeIf { it.isString }?.content
val JsonElement?.number: Double? get() = (this as? JsonPrimitive)?.takeIf { !it.isString }?.doubleOrNull
val JsonElement?.long: Long? get() = number?.toLong()
val JsonElement?.flag: Boolean get() = (this as? JsonPrimitive)?.booleanOrNull == true
val JsonElement?.items: List<JsonElement> get() = (this as? JsonArray)?.filter { it !is JsonNull }.orEmpty()
