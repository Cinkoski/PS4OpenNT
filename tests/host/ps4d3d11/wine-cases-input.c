/*
 * PROJECT:     PS4OpenNT host tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Input of wine-cases.cmake with the forms of Wine's d3d11.c; not compiled
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 */
static void test_unused(void)
{
    queue_test(test_unused);
}

START_TEST(d3d11)
{
    test_create_device_child();
    print_adapter_info();

    queue_test(test_blend);
    /* queue_test(test_disabled); */
    queue_for_each_feature_level(test_formats);
    queue_test(test_scissor);
    queue_for_each_feature_level_in_range(D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_11_0,
            test_viewports);
    queue_test(test_h264_decoder);

    run_queued_tests();

    /* These can't run in parallel; "test_comment();" is none. */
    test_generate_mips();
}
