/*
 * cyberknight — optional English translation (config switch).
 *
 * Translation: "Cyber Knight" English v1.01 by Aeon Genesis (RHDN 304) and
 * the mteam addendum v1.01 by mziab (RHDN 6723). The player supplies both
 * IPS patches. This source contains no translation data, ROM bytes or patch
 * bytes.
 *
 * Switch in ck_translation.txt beside the executable:
 *   japanese  (default, original ROM image)
 *   english   (apply cknight.ips then cyberknight_addendum_v101.ips at boot)
 * CK_TRANSLATION=english overrides the file for testing.
 *
 * Both patches fit inside the 1 MiB base image, so no image resize is needed.
 * Each patch applies through the framework's guarded image edit at boot,
 * before frame 1: source verification and changed-span invalidation keep
 * native code for every routine whose bytes do not change. The on-disk ROM
 * stays read-only. Changing TRANSLATION in the settings menu restores the
 * original image, applies the chosen language, and resets the guest while
 * preserving battery SRAM (save states do not match across languages).
 */

#include "ck_translation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "game_rtl.h"
#include "host_main.h"
#include "host_paths.h"
#include "program_sources.h"
#include "snes/snes.h"
#include "snes_settings_menu.h"

#define CK_TRANSLATION_FILE "ck_translation.txt"
#define CK_PATCH_BASE       "translations/cknight.ips"
#define CK_PATCH_ADDENDUM   "translations/cyberknight_addendum_v101.ips"

static const char *const kNames[2] = { "japanese", "english" };
static const char *const kChoices[2] = { "JAPANESE", "ENGLISH" };

static int s_choice;   /* 0: original Japanese, 1: English patch */
static int s_running;  /* value in effect this session */
static uint8_t *s_orig_image;  /* untouched 1 MiB image, for live restore */
static size_t s_orig_size;

static void LoadChoice(void)
{
  char path[1100], word[32] = "";
  if (snesrecomp_exe_dir_path(CK_TRANSLATION_FILE, path, sizeof path)) {
    FILE *f = fopen(path, "r");
    if (f) {
      if (fscanf(f, "%31s", word) == 1) {
        s_choice = !strcmp(word, "english") || !strcmp(word, "en") ||
                   !strcmp(word, "1") || !strcmp(word, "on");
      }
      fclose(f);
    }
  }
  const char *env = getenv("CK_TRANSLATION");
  if (env && *env) {
    s_choice = !strcmp(env, "english") || !strcmp(env, "en") ||
               !strcmp(env, "1") || !strcmp(env, "on");
  }
}

static int OptGet(void *ud) { (void)ud; return s_choice; }
static int RunGet(void *ud) { (void)ud; return s_running; }

static int ApplyPatchPair(const char *subdir, const char *bare,
                          size_t header_shift, uint8_t *image, size_t size);

/* Restore the untouched image, then apply the English patch pair if chosen.
 * Caller performs the guest reset so WRAM/VRAM caches cannot mix languages. */
static void ApplyLanguage(int english)
{
  if (!g_snes || !g_snes->cart || !s_orig_image) return;
  uint8_t *image = (uint8_t *)g_snes->cart->rom;
  size_t size = (size_t)g_snes->cart->romImageSize;
  if (size != s_orig_size) return;

  SnesImageEdit edit;
  if (!snes_image_edit_begin(&edit, image, size, "ck translation restore")) {
    fprintf(stderr, "[translation] cannot prepare guarded restore\n");
    return;
  }
  memcpy(edit.data, s_orig_image, size);
  if (!snes_image_edit_commit(&edit)) {
    fprintf(stderr, "[translation] guarded restore conflict\n");
    return;
  }
  if (english) {
    if (ApplyPatchPair(CK_PATCH_BASE, "cknight.ips", 512, image, size))
      ApplyPatchPair(CK_PATCH_ADDENDUM, "cyberknight_addendum_v101.ips",
                     0, image, size);
  }
  s_running = english;
  CkGameInfoUseEnglish(english);
}

static void OptSet(void *ud, int value)
{
  (void)ud;
  if (value < 0 || value > 1) return;
  s_choice = value;
  char path[1100];
  if (!snesrecomp_exe_dir_path(CK_TRANSLATION_FILE, path, sizeof path)) return;
  FILE *f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "[translation] cannot write %s\n", path);
    return;
  }
  fprintf(f, "%s\n", kNames[value]);
  fclose(f);
  /* Live switch: rebuild the image, then reset the guest while keeping
   * battery SRAM. WRAM/VRAM text caches are cleared by the hard reset.
   * Save states made in the other language do not match and are not loaded. */
  ApplyLanguage(value);
  RtlReset(1);
  fprintf(stderr, "[translation] live switch to %s; guest reset, SRAM kept\n",
          kNames[value]);
}

static size_t ReadU24(const uint8_t *p)
{
  return ((size_t)p[0] << 16) | ((size_t)p[1] << 8) | (size_t)p[2];
}

static size_t ReadU16(const uint8_t *p)
{
  return ((size_t)p[0] << 8) | (size_t)p[1];
}

/* Apply one IPS patch to the loaded cartridge image through a guarded edit.
 * header_shift is 512 for the headered Aeon Genesis patch, 0 for the addendum. */
static int ApplyIps(const char *path, uint8_t *image, size_t image_size,
                    size_t header_shift)
{
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "[translation] patch not found: %s\n", path);
    return 0;
  }
  if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
  long raw_len = ftell(f);
  if (raw_len < 8 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 0; }
  size_t len = (size_t)raw_len;
  uint8_t *buf = (uint8_t *)malloc(len);
  if (!buf || fread(buf, 1, len, f) != len) {
    free(buf);
    fclose(f);
    return 0;
  }
  fclose(f);

  if (memcmp(buf, "PATCH", 5) != 0) {
    fprintf(stderr, "[translation] %s: not an IPS patch\n", path);
    free(buf);
    return 0;
  }

  SnesImageEdit edit;
  if (!snes_image_edit_begin(&edit, image, image_size, "ck translation")) {
    fprintf(stderr, "[translation] cannot prepare guarded image edit\n");
    free(buf);
    return 0;
  }

  size_t p = 5, applied = 0, skipped = 0;
  int ok = 1;
  while (p + 3 <= len && memcmp(buf + p, "EOF", 3) != 0) {
    if (p + 5 > len) { ok = 0; break; }
    size_t off = ReadU24(buf + p);
    size_t size = ReadU16(buf + p + 3);
    p += 5;
    int in_header = off < header_shift;
    if (!in_header) off -= header_shift;
    if (size == 0) {
      if (p + 3 > len) { ok = 0; break; }
      size_t rle_size = ReadU16(buf + p);
      p += 2;
      if (rle_size == 0) rle_size = 65536;
      uint8_t value = buf[p++];
      if (in_header) continue;
      if (off <= image_size && rle_size <= image_size - off) {
        memset(edit.data + off, value, rle_size);
        applied += rle_size;
      } else {
        skipped += rle_size;
      }
    } else {
      if (size > len - p) { ok = 0; break; }
      const uint8_t *data = buf + p;
      p += size;
      if (in_header) continue;
      if (off <= image_size && size <= image_size - off) {
        memcpy(edit.data + off, data, size);
        applied += size;
      } else {
        skipped += size;
      }
    }
  }
  free(buf);
  if (!ok) {
    fprintf(stderr, "[translation] %s: truncated or corrupt IPS\n", path);
    snes_image_edit_cancel(&edit);
    return 0;
  }
  if (!snes_image_edit_commit(&edit)) {
    fprintf(stderr, "[translation] guarded image edit conflict\n");
    return 0;
  }
  fprintf(stderr, "[translation] %s applied: %zu bytes written, %zu skipped\n",
          path, applied, skipped);
  return 1;
}

static int ApplyPatchPair(const char *subdir, const char *bare,
                          size_t header_shift, uint8_t *image, size_t size)
{
  char path[1100];
  if (snesrecomp_exe_dir_path(subdir, path, sizeof path) &&
      ApplyIps(path, image, size, header_shift)) return 1;
  if (snesrecomp_exe_dir_path(bare, path, sizeof path))
    return ApplyIps(path, image, size, header_shift);
  return 0;
}

void CkTranslationOnMachineReady(void)
{
  LoadChoice();
  s_running = s_choice;
  CkGameInfoUseEnglish(s_choice);

  if (g_snes && g_snes->cart && g_snes->cart->rom && g_snes->cart->romImageSize) {
    size_t size = (size_t)g_snes->cart->romImageSize;
    s_orig_size = size;
    s_orig_image = (uint8_t *)malloc(size);
    if (s_orig_image)
      memcpy(s_orig_image, g_snes->cart->rom, size);
    else
      fprintf(stderr, "[translation] cannot snapshot original image\n");
  }

  if (s_choice && s_orig_image) {
    uint8_t *image = (uint8_t *)g_snes->cart->rom;
    /* RHDN 6723 requires the v1.01-patched image; apply in order. */
    if (ApplyPatchPair(CK_PATCH_BASE, "cknight.ips", 512, image, s_orig_size))
      ApplyPatchPair(CK_PATCH_ADDENDUM, "cyberknight_addendum_v101.ips",
                     0, image, s_orig_size);
  }

  SnesSettingItem it;
  memset(&it, 0, sizeof it);
  it.kind = kSnesSetting_Choice;
  it.label = "TRANSLATION";
  it.choices = kChoices;
  it.count = 2;
  it.get = OptGet;
  it.set = OptSet;
  it.restart = 0;
  it.running = RunGet;
  it.help = "JAPANESE (ORIGINAL) OR ENGLISH BY AEON GENESIS + MTEAM "
            "(RHDN 304, 6723). ENGLISH NEEDS BOTH IPS FILES IN "
            "translations/ BESIDE THE EXE. SWITCHING RESETS THE GAME "
            "AND KEEPS BATTERY SAVE; EACH LANGUAGE HAS ITS OWN SAVE STATES.";
  snes_settings_menu_add(&it);
}
