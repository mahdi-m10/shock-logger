# PlatformIO post-build step (platformio.ini: extra_scripts).
# Combines the bootloader, partition table and app into one flash image,
# .pio/build/<env>/firmware.merged.bin, which the Wokwi simulator boots
# (see wokwi.toml). The normal upload is unchanged.
Import("env")


def merge_bin(source, target, env):
    images = []
    for offset, path in env.get("FLASH_EXTRA_IMAGES", []):
        offset = hex(offset) if isinstance(offset, int) else env.subst(offset)
        images += [offset, '"%s"' % env.subst(path)]
    images += [env.subst("$ESP32_APP_OFFSET"), '"%s"' % target[0].get_abspath()]
    out = env.subst("$BUILD_DIR/firmware.merged.bin")
    env.Execute(" ".join(
        ['"%s"' % env.subst("$OBJCOPY"), "--chip", "esp32", "merge-bin", "-o", '"%s"' % out]
        + images))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_bin)
