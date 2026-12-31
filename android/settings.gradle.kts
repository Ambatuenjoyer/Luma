pluginManagement {
    repositories {
        google { content { includeGroupByRegex("(com\\.android|com\\.google|androidx).*") } }
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositories {
        google { content { includeGroupByRegex("(com\\.android|com\\.google|androidx).*") } }
        mavenCentral()
    }
}
rootProject.name = "luma-tablet"
include(":link")
// The connection alone builds and tests without the Android SDK: gradle -PlinkOnly :link:test
if (!providers.gradleProperty("linkOnly").isPresent) include(":app")
