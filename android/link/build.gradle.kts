plugins { alias(libs.plugins.kotlin.jvm) }

kotlin { jvmToolchain(21) }
java { sourceCompatibility = JavaVersion.VERSION_17; targetCompatibility = JavaVersion.VERSION_17 }
kotlin { compilerOptions { jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17) } }

dependencies {
    api(libs.okhttp)
    api(libs.json)
    api(libs.coroutines)
    testImplementation(libs.junit)
}

tasks.test {
    // With LUMA_HOST and LUMA_CODE from a running Core, RealCoreTest runs as well.
    inputs.property("host", providers.environmentVariable("LUMA_HOST").orElse(""))
    inputs.property("code", providers.environmentVariable("LUMA_CODE").orElse(""))
    testLogging { events("passed", "skipped", "failed"); showStandardStreams = true; exceptionFormat = org.gradle.api.tasks.testing.logging.TestExceptionFormat.FULL }
}
