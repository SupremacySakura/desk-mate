plugins {
    id("com.android.application")
}

val repoRoot = rootProject.projectDir.resolve("../..").canonicalFile
val rustRoot = repoRoot.resolve("rust")
val rustJniLibs = layout.buildDirectory.dir("generated/deskmateJniLibs")
val rustTargets = mapOf(
    "arm64-v8a" to "aarch64-linux-android",
    "armeabi-v7a" to "armv7-linux-androideabi",
    "x86_64" to "x86_64-linux-android"
)

android {
    namespace = "dev.deskmate.client"
    compileSdk = 35

    defaultConfig {
        applicationId = "dev.deskmate.client"
        minSdk = 26
        targetSdk = 35
        versionCode = 35
        versionName = "2.6.0"
        ndk {
            abiFilters += rustTargets.keys
        }
    }

    signingConfigs {
        val releaseStorePath = System.getenv("ANDROID_KEYSTORE_PATH")
            ?: System.getenv("RELEASE_KEYSTORE")
        val releaseStorePassword = System.getenv("ANDROID_KEYSTORE_PASSWORD")
            ?: System.getenv("RELEASE_KEYSTORE_PASS")
        val releaseKeyAlias = System.getenv("ANDROID_KEY_ALIAS")
            ?: System.getenv("RELEASE_KEY_ALIAS")
        val releaseKeyPassword = System.getenv("ANDROID_KEY_PASSWORD")
            ?: System.getenv("RELEASE_KEY_PASS")
            ?: releaseStorePassword
        if (!releaseStorePath.isNullOrBlank()
            && !releaseStorePassword.isNullOrBlank()
            && !releaseKeyAlias.isNullOrBlank()
        ) {
            create("release") {
                storeFile = file(releaseStorePath)
                storePassword = releaseStorePassword
                keyAlias = releaseKeyAlias
                keyPassword = releaseKeyPassword
            }
        }
    }

    buildTypes {
        release {
            val releaseSigning = signingConfigs.findByName("release")
            if (releaseSigning != null) {
                signingConfig = releaseSigning
            }
        }
    }

    sourceSets.getByName("main").jniLibs.srcDir(rustJniLibs)

    buildFeatures {
        prefab = false
        viewBinding = false
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            // Matches android:extractNativeLibs="true" in AndroidManifest.xml.
            useLegacyPackaging = true
        }
    }
}

val buildDeskMateRust by tasks.registering(Exec::class) {
    commandLine("bash", repoRoot.resolve("scripts/build-mobile-rust.sh"), "--target", "android", "--check")
    // Let scripts/build-mobile-rust.sh pick the latest installed NDK under the
    // SDK (or an explicit NDK env override) instead of requiring AGP's default
    // ndkVersion during task configuration.
    System.getenv("NDK")?.let { environment("NDK", it) }
    environment("ANDROID_HOME", android.sdkDirectory.absolutePath)
    environment("DESKMATE_ANDROID_RUST_TARGETS", rustTargets.values.joinToString(" "))
    inputs.files(fileTree(rustRoot) {
        include("Cargo.toml", "Cargo.lock", "crates/**/Cargo.toml", "crates/**/src/**/*.rs")
    }, repoRoot.resolve("scripts/build-mobile-rust.sh"),
       file("src/main/java/dev/deskmate/client/NativeBridge.java"))
    outputs.dir(rustJniLibs)
    doLast {
        rustTargets.forEach { (abi, target) ->
            copy {
                from(rustRoot.resolve("target/$target/release/libdeskmate_android_ffi.so"))
                into(rustJniLibs.get().dir(abi))
            }
        }
    }
}

tasks.named("preBuild") {
    dependsOn(buildDeskMateRust)
}

dependencies {
    // The client only uses framework APIs (Activity, SurfaceView, UsbManager,
    // MediaCodec via NDK), so there are no library dependencies to download.
}
