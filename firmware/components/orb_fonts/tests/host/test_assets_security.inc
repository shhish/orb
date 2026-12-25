/* Runtime fuse APIs, not Kconfig: old stamps must not grant body trust in
 * secure-boot/plain-flash mode, including stamps made by a prior mode. */
static void test_security_states(const uint8_t *original)
{
    static const struct { bool secure, encrypted, cached; } states[] = {
        {false, false, true}, {true, false, false}, {true, true, true},
    };
    for (unsigned i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        memcpy(s_flash, original, sizeof(s_flash));
        s_secure_boot = s_flash_encrypted = false;
        assert(forget_stamp() == ESP_OK);
        reboot_fixture();
        assert(orb_assets_init() == ESP_OK && s_saved_valid);
        s_secure_boot = states[i].secure;
        s_flash_encrypted = states[i].encrypted;
        unsigned signatures = s_signatures, writes = s_stamp_writes, reads = s_stamp_reads;
        for (unsigned boot = 0; boot < 2; boot++) {
            reboot_fixture();
            assert(orb_assets_init() == ESP_OK);
        }
        assert(s_stamp_writes == writes);
        assert(s_signatures == signatures + (states[i].cached ? 0 : 2));
        assert(s_stamp_reads == reads + (states[i].cached ? 2 : 0));
        /* An installer must obey the same policy as boot. */
        assert(orb_assets_begin_update() == ESP_OK && !s_saved_valid);
        assert(orb_assets_verify_partition(&s_partition, sizeof(s_flash), NULL) == ESP_OK);
        assert(s_stamp_writes == writes + (states[i].cached ? 1 : 0));
        assert(s_saved_valid == states[i].cached);
        orb_assets_end_update();
        reboot_fixture();
        signatures = s_signatures;
        assert(orb_assets_init() == ESP_OK);
        assert(s_signatures == signatures + (states[i].cached ? 0 : 1));
        if (!states[i].cached) {
            /* Preserve a formerly valid identity/stamp and change only a body
             * byte. Even with NVS unavailable, plain-flash secure boot cannot
             * skip the full digest or expose that body to the font parser. */
            s_saved_valid = true;
            s_flash[111] ^= 1;
            s_nvs_fail = true;
            reboot_fixture();
            assert(orb_assets_init() == ESP_ERR_INVALID_CRC && !s_trusted);
            assert(s_stamp_reads == reads && s_stamp_writes == writes);
            s_nvs_fail = false;
        }
        printf("security state secure=%d encrypted=%d: %s; boot/install policy passed\n",
               states[i].secure, states[i].encrypted, states[i].cached ? "stamp allowed" : "always full verification");
    }
    s_secure_boot = s_flash_encrypted = false;
    memcpy(s_flash, original, sizeof(s_flash));
    reboot_fixture();
}
