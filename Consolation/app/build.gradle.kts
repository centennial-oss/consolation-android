import java.io.File
import java.util.Properties
import com.github.triplet.gradle.androidpublisher.ReleaseStatus

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.play.publisher)
}

/** Prefer Consolation/keystore.properties, then repo-root keystore.properties (Gradle root is Consolation/). */
val keystorePropertiesFile: File =
    listOf(
        rootProject.file("keystore.properties"),
        rootProject.rootDir.parentFile.resolve("keystore.properties"),
    ).firstOrNull { it.exists() } ?: rootProject.file("keystore.properties")

val keystoreProperties = Properties()
if (keystorePropertiesFile.exists()) {
    keystorePropertiesFile.inputStream().use { keystoreProperties.load(it) }
}

/** Prefer Consolation/build.properties, then repo-root build.properties. */
val buildPropertiesFile: File =
    listOf(
        rootProject.file("build.properties"),
        rootProject.rootDir.parentFile.resolve("build.properties"),
    ).firstOrNull { it.exists() } ?: rootProject.file("build.properties")

val buildProperties = Properties()
if (buildPropertiesFile.exists()) {
    buildPropertiesFile.inputStream().use { buildProperties.load(it) }
}

val appVersionCode: Int =
    buildProperties.getProperty("consolation.build.number")?.toIntOrNull() ?: 1
val appVersionName: String =
    buildProperties.getProperty("consolation.build.version") ?: "1.0.0"

val nativeReleaseInDebug: Boolean =
    findProperty("consolation.uvccamera.nativeReleaseInDebug")?.toString()?.toBoolean() == true

val debugNativeUvcRuntimeDiag: Boolean =
    Regex("""ENABLE_UVC_RUNTIME_DIAG\s*=\s*1""")
        .containsMatchIn(
            project.file("src/debug/java/org/centennialoss/consolation/DebugAutoStartPlayback.kt")
                .takeIf { it.exists() }
                ?.readText()
                .orEmpty()
        )

/** Optional isoch transfer ring depth for bundled libuvc (default 24 when unset). Range 3…128. */
val libuvcNumTransferBufs: Int? =
    findProperty("consolation.libuvc.numTransferBuffers")?.toString()?.trim()?.toIntOrNull()
        ?.takeIf { candidate -> candidate in 3..128 }

/**
 * Packages the repo-root THIRD_PARTY_NOTICES.txt as an asset, so the notices the app
 * shows (About > Open-source licenses) are the same file the repository ships.
 */
abstract class PackageThirdPartyNoticesTask : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val notices: RegularFileProperty

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun run() {
        val out = outputDir.get().asFile
        out.mkdirs()
        notices.get().asFile.copyTo(File(out, "third_party_notices.txt"), overwrite = true)
    }
}

val packageThirdPartyNotices =
    tasks.register<PackageThirdPartyNoticesTask>("packageThirdPartyNotices") {
        notices.set(rootProject.rootDir.parentFile.resolve("THIRD_PARTY_NOTICES.txt"))
    }

androidComponents {
    onVariants { variant ->
        variant.sources.assets?.addGeneratedSourceDirectory(
            packageThirdPartyNotices,
            PackageThirdPartyNoticesTask::outputDir,
        )
    }
}

android {
    namespace = "org.centennialoss.consolation"
    compileSdk {
        version = release(36) {
            minorApiLevel = 1
        }
    }

    defaultConfig {
        applicationId = "org.centennialoss.consolation"
        minSdk = libs.versions.minSdk.get().toInt()
        targetSdk = 36
        versionCode = appVersionCode
        versionName = appVersionName

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"

        ndk {
            abiFilters += listOf("armeabi-v7a", "arm64-v8a")
        }

        externalNativeBuild {
            ndkBuild {
                libuvcNumTransferBufs?.let { count ->
                    arguments += "-DLIBUVC_NUM_TRANSFER_BUFS=$count"
                }
            }
        }
    }

    signingConfigs {
        create("release") {
            if (keystorePropertiesFile.exists()) {
                val storeFileProp = keystoreProperties["storeFile"] as String
                storeFile =
                    File(storeFileProp).let { path ->
                        if (path.isAbsolute) path else rootProject.file(storeFileProp)
                    }
                storePassword = keystoreProperties["storePassword"] as String
                keyAlias = keystoreProperties["keyAlias"] as String
                keyPassword = keystoreProperties["keyPassword"] as String
            }
        }
    }

    buildTypes {
        debug {
            if (debugNativeUvcRuntimeDiag) {
                externalNativeBuild {
                    ndkBuild {
                        arguments += listOf("APP_CFLAGS+=-DUVC_RUNTIME_DIAG_ENABLED=1")
                    }
                }
            }
            if (nativeReleaseInDebug) {
                isJniDebuggable = false
                externalNativeBuild {
                    ndkBuild {
                        arguments += listOf("APP_OPTIM=release")
                    }
                }
            }
        }
        release {
            if (keystorePropertiesFile.exists()) {
                signingConfig = signingConfigs.getByName("release")
            }
            isMinifyEnabled = true
            isShrinkResources = true
            isDebuggable = false
            isJniDebuggable = false
            isProfileable = false
            /* R8 minify strips AppLog.v/d/i and matching android.util.Log calls (see proguard-rules.pro). */
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            /* utilbase.h: strip LOGx for all JNI modules that include localdefines.h */
            externalNativeBuild {
                ndkBuild {
                    arguments += listOf("APP_CPPFLAGS+=-DAPP_NATIVE_LOG_SILENT")
                }
            }
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    buildFeatures {
        buildConfig = true
        compose = true
    }
    externalNativeBuild {
        ndkBuild {
            path = file("src/main/jni/Android.mk")
        }
    }
}

play {
    serviceAccountCredentials.set(
        rootProject.file(
            providers.gradleProperty("consolation.play.serviceAccountCredentials")
                .orElse("play-service-account.json")
                .get()
        )
    )
    artifactDir.set(rootProject.layout.projectDirectory.dir("app/build/outputs/bundle/release"))
    track.set(providers.gradleProperty("consolation.play.track").orElse("internal"))
    releaseName.set(providers.gradleProperty("consolation.play.releaseName").orElse(appVersionName))
    releaseStatus.set(
        providers.gradleProperty("consolation.play.releaseStatus")
            .map { ReleaseStatus.valueOf(it.uppercase()) }
            .orElse(ReleaseStatus.COMPLETED)
    )
}

dependencies {
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.appcompat)
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.activity.ktx)
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.lifecycle.runtime.compose)
    implementation(libs.androidx.lifecycle.runtime.ktx)
    implementation(libs.kotlinx.coroutines.android)
    implementation(libs.material)
    debugImplementation(libs.androidx.compose.ui.tooling)
    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(libs.androidx.junit)
}
