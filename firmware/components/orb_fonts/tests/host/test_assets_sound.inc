/* Small valid PCM palette, exercising the actual device consumer and real
 * orb_memory accounting. Playback must survive flash being unavailable/erased. */
static void test_sound_resident(const uint8_t *original)
{
    memcpy(s_flash, original, sizeof(s_flash));
    const unsigned sounds = 24 + 16 * ORB_SOUND_CUE_COUNT + 2 * ORB_SOUND_CUE_COUNT;
    const unsigned payload = 32 + 48 + sounds;
    write32(s_flash + 8, 2); write32(s_flash + 16, payload); write32(s_flash + 28, 2);
    memset(s_flash + 64, 0, payload);
    memcpy(s_flash + 64, "ORBBNDL2", 8);
    write32(s_flash + 72, 2); write32(s_flash + 76, 32); write32(s_flash + 80, 48);
    write32(s_flash + 84, 80); write32(s_flash + 88, sounds); write32(s_flash + 92, payload);
    uint8_t *pcm_pack = s_flash + 144;
    memcpy(pcm_pack, "ORBSOUND", 8);
    write32(pcm_pack + 8, 1); write32(pcm_pack + 12, ORB_SOUND_SAMPLE_RATE);
    write32(pcm_pack + 16, ORB_SOUND_CUE_COUNT); write32(pcm_pack + 20, sounds);
    for (unsigned cue = 0; cue < ORB_SOUND_CUE_COUNT; cue++) {
        uint8_t *entry = pcm_pack + 24 + cue * 16;
        unsigned offset = 24 + 16 * ORB_SOUND_CUE_COUNT + cue * 2;
        write32(entry, cue); write32(entry + 4, offset); write32(entry + 8, 1);
        write32(entry + 12, orb_sound_is_alert(cue));
        pcm_pack[offset] = cue + 1;
    }
    memset(s_flash + 32, 0, 32);
    for (unsigned i = 0; i < payload; i++) s_flash[32 + i % 32] ^= s_flash[64 + i];
    reboot_fixture();
    assert(orb_assets_init() == ESP_OK);
    size_t margin = orb_memory_cache_margin();
    assert(orb_sound_pcm_init() && orb_sound_pcm_bytes() == sounds);
    orb_memory_stats_t sound;
    orb_memory_get(ORB_MEMORY_SOUND, &sound);
    assert(sound.used == sounds && orb_memory_cache_used() == 0);
    assert(orb_memory_cache_margin() == margin);
    size_t reads = s_read_bytes, calls = s_read_calls;
    s_read_fail = true;
    assert(orb_sound_pcm_init()); /* Once-only resident; no second flash load. */
    assert(orb_assets_begin_update() == ESP_OK);
    memset(pcm_pack, 0, sounds);
    for (unsigned cue = 0; cue < ORB_SOUND_CUE_COUNT; cue++) {
        int16_t sample;
        assert(orb_sound_pcm_count(cue) == 1);
        assert(orb_sound_pcm(cue, 0, &sample, 1) == 1 && sample == (int16_t)(cue + 1));
    }
    assert(s_read_bytes == reads && s_read_calls == calls);
    orb_assets_end_update();
    orb_assets_free_sounds((void *)s_pack); s_pack = NULL; s_size = 0;
    orb_memory_get(ORB_MEMORY_SOUND, &sound);
    assert(sound.used == 0 && orb_memory_cache_used() == 0);
    s_read_fail = false;
    puts("sound resident: owned once-only PCM, balanced failures, no playback flash reads, survives OTA erase");
}
