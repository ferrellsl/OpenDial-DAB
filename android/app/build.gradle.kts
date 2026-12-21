import java.util.Properties

plugins {
    alias(libs.plugins.android.application)
}

// The release signing key is NOT in this repository. It is described by "keystore.properties"
// in the android/ folder (git ignores it):
//     storeFile=C:/path/to/key.jks
//     storePassword=...
//     keyAlias=...
//     keyPassword=...
// Without that file the release build is simply unsigned; anyone building from source makes
// their own key.
val keystoreProperties = Properties()
val keystorePropertiesFile = rootProject.file("keystore.properties")
if (keystorePropertiesFile.exists()) {
    keystorePropertiesFile.inputStream().use { keystoreProperties.load(it) }
}
val haveKey = listOf("storeFile", "storePassword", "keyAlias", "keyPassword")
    .all { !keystoreProperties.getProperty(it).isNullOrBlank() }

android {
    namespace = "io.github.ferrellsl.opendialdab"
    ndkVersion = "30.0.16248370"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = "io.github.ferrellsl.opendialdab"
        minSdk = 26
        targetSdk = 37
        versionCode = 6
        versionName = "0.5.1"

        // 64-bit and 32-bit ARM phones; -Pabi=x86_64 builds for the emulator.
        ndk {
            abiFilters += (findProperty("abi") as String?)?.split(",")
                ?: listOf("arm64-v8a", "armeabi-v7a")
        }
    }

    signingConfigs {
        create("release") {
            if (haveKey) {
                storeFile = file(keystoreProperties.getProperty("storeFile"))
                storePassword = keystoreProperties.getProperty("storePassword")
                keyAlias = keystoreProperties.getProperty("keyAlias")
                keyPassword = keystoreProperties.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        getByName("debug") {
            applicationIdSuffix = ".debug"
            versionNameSuffix = "-dev"
        }
        release {
            optimization {
                enable = false
            }
            if (haveKey) signingConfig = signingConfigs.getByName("release")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}

// Cover art: the live lookup test (CoverArtLiveTest) only runs with -PcoverArtLive.
tasks.withType<Test>().configureEach {
    if (project.hasProperty("coverArtLive")) systemProperty("coverart.live", "true")
}

dependencies {
    testImplementation(libs.junit)
    testImplementation("org.json:json:20240303")    // the real org.json for CoverArtLookup in unit tests
    implementation(libs.androidx.appcompat)
    implementation(libs.androidx.core.ktx)
    implementation(libs.material)
}
