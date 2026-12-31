plugins {
    alias(libs.plugins.android)
    alias(libs.plugins.kotlin.android)
    alias(libs.plugins.compose)
}

// Build numbers come from GitHub and only grow, so Android accepts each one over the one before.
val build = providers.gradleProperty("build").orElse("1").get().toInt()
val version = providers.gradleProperty("label").orElse(providers.fileContents(rootProject.layout.projectDirectory.file("../VERSION")).asText.map { it.trim() + " local" }).get()

android {
    namespace = "luma.tablet"
    compileSdk = 36
    buildToolsVersion = "36.0.0"
    defaultConfig {
        applicationId = "io.github.ambatuenjoyer.luma"
        minSdk = 29 // Android 10, the last one Samsung made for the Tab S4.
        // From 37 on Android asks the person before an app may use the home network.
        targetSdk = 36
        versionCode = build
        versionName = version
    }
    // Android updates an app only if the same key signed it. GitHub has that key as a secret, see docs/TABLET.md.
    // Without it, as in a build at home, the key is this machine's own.
    val keys = System.getenv("LUMA_KEYSTORE")?.takeIf { it.isNotEmpty() }
    if (keys != null) signingConfigs.create("luma") {
        storeFile = file(keys)
        storePassword = "luma-tablet" // The file is the secret, not this.
        keyAlias = "luma"
        keyPassword = "luma-tablet"
    }
    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "rules.pro")
            signingConfig = signingConfigs[if (keys != null) "luma" else "debug"]
        }
    }
    // The icon font and its licence are the ones the desktop uses.
    sourceSets["main"].assets.srcDir("../../assets")
    androidResources { ignoreAssetsPattern = "!Luma.ico:!simple-icons.ttf:!SIMPLE-ICONS-LICENSE.txt:!.*" }
    buildFeatures { buildConfig = true }
    compileOptions { sourceCompatibility = JavaVersion.VERSION_17; targetCompatibility = JavaVersion.VERSION_17 }
    testOptions {
        unitTests.isIncludeAndroidResources = true
        // Robolectric loads Android itself from Maven Central, which turns busy build machines away. This is Google's copy of it.
        unitTests.all {
            it.systemProperty("robolectric.dependency.repo.url", "https://maven-central.storage-download.googleapis.com/maven2")
            it.systemProperty("robolectric.dependency.repo.id", "mirror")
        }
    }
    lint { warningsAsErrors = false; abortOnError = true }
}

kotlin { compilerOptions { jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17) } }

dependencies {
    implementation(project(":link"))
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.foundation)
    implementation(libs.activity.compose)
    testImplementation(platform(libs.compose.bom))
    testImplementation(libs.compose.ui.test)
    testImplementation(libs.robolectric)
    testImplementation(libs.junit)
    debugImplementation(libs.compose.ui.test.manifest)
}
