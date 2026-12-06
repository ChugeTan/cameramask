import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    // AGP 9 起内置 Kotlin 支持，无需再应用 org.jetbrains.kotlin.android。
    id("com.android.application")
}

// 构建输出目录可重定向到工作区之外（OneDrive 同步目录下的重解析点/硬链接会让 Gradle 无法快照输出）。
val cmBuildRoot: String? = System.getenv("CM_ANDROID_BUILD_DIR")
if (cmBuildRoot != null) {
    layout.buildDirectory = file("$cmBuildRoot/app")
}

android {
    namespace = "com.cameramask.app"
    compileSdk = 37

    defaultConfig {
        applicationId = "com.cameramask.app"
        minSdk = 26
        targetSdk = 37
        versionCode = 1
        versionName = "1.0.0"
        ndk {
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
    }

    // 签名密钥不入库：存在 keystore/cameramask-release.jks 时才启用正式签名，
    // 否则 release 构建回退到 debug 签名，保证克隆后无需任何本地密钥即可出包。
    val releaseKeystore = rootProject.file("keystore/cameramask-release.jks")
    if (releaseKeystore.exists()) {
        signingConfigs {
            create("release") {
                storeFile = releaseKeystore
                storePassword = "cameramask"
                keyAlias = "cameramask"
                keyPassword = "cameramask"
            }
        }
    }

    buildTypes {
        getByName("release") {
            isMinifyEnabled = false
            signingConfigs.findByName("release")?.let { signingConfig = it }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "4.1.2"
            if (cmBuildRoot != null) {
                buildStagingDirectory = file("$cmBuildRoot/cxx")
            }
        }
    }

    sourceSets {
        getByName("main") {
            // ONNX Runtime 预编译库（与 CMake 中的 IMPORTED 目标同一份文件）。
            jniLibs.directories += "../third_party/onnxruntime/lib"
        }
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

kotlin {
    compilerOptions {
        jvmTarget.set(JvmTarget.JVM_17)
    }
}

dependencies {
    implementation("androidx.camera:camera-core:1.7.0")
    implementation("androidx.camera:camera-camera2:1.7.0")
    implementation("androidx.camera:camera-lifecycle:1.7.0")
    implementation("androidx.appcompat:appcompat:1.8.0")
}
