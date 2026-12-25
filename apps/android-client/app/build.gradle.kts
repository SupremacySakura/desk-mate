plugins {
    id("com.android.application")
}

val coreDir = rootProject.file(
    providers.gradleProperty("deskmate.coreDir").getOrElse("../../core")
)

android {
    namespace = "dev.deskmate.client"
    compileSdk = 35

    defaultConfig {
        applicationId = "dev.deskmate.client"
        minSdk = 26
        targetSdk = 35
        versionCode = 27
        versionName = "2.2.0"
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DDESKMATE_CORE_DIR=${coreDir.absolutePath}",
                    "-DDESKMATE_COMMON_DIR=${rootProject.projectDir.parentFile}/common"
                )
                cppFlags += listOf("-std=c++20", "-Wall", "-Wextra")
            }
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

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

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
            useLegacyPackaging = false
        }
    }
}

dependencies {
    // The client only uses framework APIs (Activity, SurfaceView, UsbManager,
    // MediaCodec via NDK), so there are no library dependencies to download.
}
