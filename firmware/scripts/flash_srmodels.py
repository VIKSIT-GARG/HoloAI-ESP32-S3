import os

Import("env")

platform = env.PioPlatform()
board_config = env.BoardConfig()
build_mcu = board_config.get("build.mcu", "esp32s3").lower()
libs_dir = platform.get_package_dir("framework-arduinoespressif32-libs")

if libs_dir:
    candidates = [
        os.path.join(libs_dir, build_mcu, "esp_sr", "srmodels.bin"),
        os.path.join(libs_dir, build_mcu, "bin", "srmodels.bin"),
    ]
    for path in candidates:
        if os.path.isfile(path):
            print(f"[HoloAI] Adding ESP-SR model partition image at 0xC10000: {path}")
            env.Append(FLASH_EXTRA_IMAGES=[("0xC10000", path)])
            break
