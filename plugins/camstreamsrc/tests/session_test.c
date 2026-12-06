#include <camstream/gst/camstreamsrc.h>

#include <gst/gst.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if (!(condition))                                                                          \
        {                                                                                          \
            fprintf(stderr, "camstreamsrc test failed at line %d: %s\n", __LINE__, #condition);    \
            goto cleanup;                                                                          \
        }                                                                                          \
    } while (0)

typedef struct observations
{
    GMutex lock;
    GCond ready;
    guint received;
    gboolean valid;
    GstClockTime previous_pts;
    GstBuffer* held;
    gboolean padded;
} observations;

static void on_handoff(GstElement* sink, GstBuffer* buffer, GstPad* pad, gpointer user_data)
{
    (void)sink;
    observations* observed = user_data;
    g_mutex_lock(&observed->lock);
    const guint sequence = observed->received;
    if (sequence < 3U)
    {
        GstCaps* caps = gst_pad_get_current_caps(pad);
        const GstStructure* fields = caps == NULL ? NULL : gst_caps_get_structure(caps, 0U);
        gint width = 0;
        gint height = 0;
        gint rate_n = 0;
        gint rate_d = 0;
        const gchar* format = fields == NULL ? NULL : gst_structure_get_string(fields, "format");
        if (fields == NULL || strcmp(gst_structure_get_name(fields), "video/x-raw") != 0 ||
                format == NULL || strcmp(format, "YUY2") != 0 ||
                !gst_structure_get_int(fields, "width", &width) ||
                !gst_structure_get_int(fields, "height", &height) ||
                !gst_structure_get_fraction(fields, "framerate", &rate_n, &rate_d) ||
                rate_n != 30 || rate_d != 1 || width != (observed->padded ? 2 : 64) ||
                height != (observed->padded ? 2 : 48))
        {
            observed->valid = FALSE;
        }
        if (caps != NULL)
        {
            gst_caps_unref(caps);
        }

        GstMapInfo map = GST_MAP_INFO_INIT;
        if (!gst_buffer_map(buffer, &map, GST_MAP_READ))
        {
            observed->valid = FALSE;
        }
        else
        {
            if (map.size != (observed->padded ? 8U : 64U * 48U * 2U))
            {
                observed->valid = FALSE;
            }
            for (gsize index = 0U; index < map.size; ++index)
            {
                if (map.data[index] !=
                        (guint8)(((observed->padded ? sequence * 2U : sequence) + index) & 0xffU))
                {
                    observed->valid = FALSE;
                    break;
                }
            }
            gst_buffer_unmap(buffer, &map);
        }
        if (!GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer)) ||
                (sequence > 0U && GST_BUFFER_PTS(buffer) < observed->previous_pts) ||
                GST_BUFFER_DURATION(buffer) != GST_SECOND / 30U ||
                ((sequence == 0U || observed->padded) &&
                        !GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT)))
        {
            observed->valid = FALSE;
        }
        observed->previous_pts = GST_BUFFER_PTS(buffer);
        if (sequence == 0U)
        {
            observed->held = gst_buffer_ref(buffer);
        }
    }
    ++observed->received;
    g_cond_signal(&observed->ready);
    g_mutex_unlock(&observed->lock);
}

static gboolean wait_for_frames(observations* observed)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    g_mutex_lock(&observed->lock);
    while (observed->received < 3U &&
            g_cond_wait_until(&observed->ready, &observed->lock, deadline))
    {
    }
    const gboolean success = observed->received >= 3U && observed->valid;
    g_mutex_unlock(&observed->lock);
    return success;
}

static gboolean run_session(const char* module, const char* identifier, gboolean expect_error,
        gboolean fail_allocation, gboolean expect_timeout)
{
    observations observed = {.valid = TRUE};
    gboolean passed = FALSE;
    gboolean module_loaded = FALSE;
    gboolean camera_opened = FALSE;
    gboolean camera_started = FALSE;
    gboolean source_bound = FALSE;
    gboolean elements_added = FALSE;
    gboolean pipeline_quiescent = FALSE;
    gboolean held_mapped = FALSE;
    camstream_camera* camera = NULL;
    GstElement* pipeline = NULL;
    GstElement* source = NULL;
    GstElement* sink = NULL;
    GstBus* bus = NULL;
    GstMessage* message = NULL;
    GError* error = NULL;
    gchar* debug = NULL;
    GstMapInfo held_map = GST_MAP_INFO_INIT;
    gulong handoff_handler = 0U;

    observed.padded = strcmp(identifier, "padded") == 0;
    g_mutex_init(&observed.lock);
    g_cond_init(&observed.ready);
    CHECK(camstream_camera_hal_load_backend(module) == CAMSTREAM_CAMERA_STATUS_OK);
    module_loaded = TRUE;
    CHECK(camstream_camera_create(&camera) == CAMSTREAM_CAMERA_STATUS_OK);
    CHECK(camstream_camera_open(camera, identifier) == CAMSTREAM_CAMERA_STATUS_OK);
    camera_opened = TRUE;
    camstream_camera_stream_config_v1 requested = {
            .abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1, .struct_size = sizeof(requested)};
    CHECK(camstream_camera_get_stream_configuration(camera, 0U, &requested) ==
            CAMSTREAM_CAMERA_STATUS_OK);
    camstream_camera_stream_config_v1 active = {
            .abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1, .struct_size = sizeof(active)};
    CHECK(camstream_camera_configure(camera, &requested, &active) == CAMSTREAM_CAMERA_STATUS_OK);
    CHECK(camstream_camera_start(camera) == CAMSTREAM_CAMERA_STATUS_OK);
    camera_started = TRUE;

    pipeline = gst_pipeline_new("camstream-session-test");
    source = gst_element_factory_make("camstreamsrc", "camera");
    sink = gst_element_factory_make("fakesink", "sink");
    CHECK(pipeline != NULL && source != NULL && sink != NULL);
#ifndef GST_DISABLE_GST_DEBUG
    GstDebugCategory* category = NULL;
    GST_DEBUG_CATEGORY_GET(category, "camstreamsrc");
    CHECK(category != NULL);
#endif
    CHECK(camstream_src_bind(CAMSTREAM_SRC(source), camera, &active));
    source_bound = TRUE;
    g_object_set(sink, "signal-handoffs", TRUE, "sync", FALSE, NULL);
    handoff_handler = g_signal_connect(sink, "handoff", G_CALLBACK(on_handoff), &observed);
    gst_bin_add_many(GST_BIN(pipeline), source, sink, NULL);
    elements_added = TRUE;
    CHECK(gst_element_link(source, sink));
    if (fail_allocation)
    {
        camstream_src_test_fail_allocation_once(CAMSTREAM_SRC(source));
    }
    bus = gst_element_get_bus(pipeline);
    CHECK(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
    if (g_strcmp0(g_getenv("CAMSTREAM_TEST_FAIL_AFTER_PLAYING"), "1") == 0)
    {
        CHECK(wait_for_frames(&observed));
        CHECK(FALSE);
    }

    if (expect_error)
    {
        message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
        CHECK(message != NULL);
        gst_message_parse_error(message, &error, &debug);
        CHECK(error != NULL);
        g_error_free(error);
        error = NULL;
        g_free(debug);
        debug = NULL;
        gst_message_unref(message);
        message = NULL;
        g_mutex_lock(&observed.lock);
        const gboolean no_frames = observed.received == 0U;
        g_mutex_unlock(&observed.lock);
        CHECK(no_frames);
    }
    else if (expect_timeout)
    {
        CHECK(gst_element_get_state(pipeline, NULL, NULL, 2 * GST_SECOND) !=
                GST_STATE_CHANGE_FAILURE);
        g_usleep(150000U);
    }
    else
    {
        CHECK(wait_for_frames(&observed));
    }

    const gint64 stop_started = g_get_monotonic_time();
    camstream_src_request_stop(CAMSTREAM_SRC(source));
    CHECK(gst_element_set_state(pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE);
    GstState final_state = GST_STATE_VOID_PENDING;
    CHECK(gst_element_get_state(pipeline, &final_state, NULL, 5 * GST_SECOND) ==
                    GST_STATE_CHANGE_SUCCESS &&
            final_state == GST_STATE_NULL);
    pipeline_quiescent = TRUE;
    if (expect_error)
    {
        pipeline_quiescent = FALSE;
        CHECK(gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE);
        CHECK(gst_element_set_state(pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE);
        final_state = GST_STATE_VOID_PENDING;
        CHECK(gst_element_get_state(pipeline, &final_state, NULL, 5 * GST_SECOND) ==
                        GST_STATE_CHANGE_SUCCESS &&
                final_state == GST_STATE_NULL);
        pipeline_quiescent = TRUE;
    }
    g_mutex_lock(&observed.lock);
    const gboolean no_timeout_frames = observed.received == 0U;
    g_mutex_unlock(&observed.lock);
    CHECK(!expect_timeout ||
            (no_timeout_frames && g_get_monotonic_time() - stop_started < G_TIME_SPAN_SECOND));
    if (strcmp(identifier, "invalid-frame") == 0)
    {
        CHECK(camstream_camera_wait_frame(camera, 1U) == CAMSTREAM_CAMERA_STATUS_INVALID_STATE);
        char diagnostic[256] = {0};
        CHECK(camstream_camera_get_last_error(camera, diagnostic, sizeof(diagnostic)) ==
                CAMSTREAM_CAMERA_STATUS_OK);
        CHECK(strstr(diagnostic, "ownership cleanup is unresolved") != NULL);
    }
    CHECK(camstream_src_retry_pending_release(CAMSTREAM_SRC(source)));
    CHECK(camstream_src_bind(CAMSTREAM_SRC(source), NULL, NULL));
    source_bound = FALSE;
    CHECK(camstream_camera_stop(camera) == CAMSTREAM_CAMERA_STATUS_OK);
    camera_started = FALSE;
    CHECK(camstream_camera_close(camera) == CAMSTREAM_CAMERA_STATUS_OK);
    camera_opened = FALSE;
    camstream_camera_destroy(camera);
    camera = NULL;
    CHECK(camstream_camera_hal_unload_backend() == CAMSTREAM_CAMERA_STATUS_OK);
    module_loaded = FALSE;

    if (observed.held != NULL)
    {
        CHECK(gst_buffer_map(observed.held, &held_map, GST_MAP_READ));
        held_mapped = TRUE;
        CHECK(held_map.size == (observed.padded ? 8U : 64U * 48U * 2U) && held_map.data[0] == 0U &&
                held_map.data[1] == 1U);
        gst_buffer_unmap(observed.held, &held_map);
        held_mapped = FALSE;
    }
    passed = TRUE;

cleanup:
    if (source_bound)
    {
        camstream_src_request_stop(CAMSTREAM_SRC(source));
    }
    if (pipeline != NULL && !pipeline_quiescent)
    {
        GstState state = GST_STATE_VOID_PENDING;
        if (gst_element_set_state(pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE ||
                gst_element_get_state(pipeline, &state, NULL, 5 * GST_SECOND) !=
                        GST_STATE_CHANGE_SUCCESS ||
                state != GST_STATE_NULL)
        {
            /* Returning would expire the stack observation while a callback may still use it. */
            fputs("camstreamsrc test cleanup: pipeline did not quiesce\n", stderr);
            fflush(stderr);
            _Exit(1);
        }
        pipeline_quiescent = TRUE;
    }
    if (handoff_handler != 0U)
    {
        g_signal_handler_disconnect(sink, handoff_handler);
    }
    if (source_bound)
    {
        if (!camstream_src_retry_pending_release(CAMSTREAM_SRC(source)) ||
                !camstream_src_bind(CAMSTREAM_SRC(source), NULL, NULL))
        {
            fputs("camstreamsrc test cleanup: HAL token or source binding unresolved\n", stderr);
            fflush(stderr);
            _Exit(1);
        }
    }
    if (camera != NULL)
    {
        if (camera_started && camstream_camera_stop(camera) != CAMSTREAM_CAMERA_STATUS_OK)
        {
            fputs("camstreamsrc test cleanup: HAL stop failed\n", stderr);
            passed = FALSE;
        }
        else
        {
            camera_started = FALSE;
        }
        if (!camera_started && camera_opened &&
                camstream_camera_close(camera) != CAMSTREAM_CAMERA_STATUS_OK)
        {
            fputs("camstreamsrc test cleanup: HAL close failed\n", stderr);
            passed = FALSE;
        }
        camstream_camera_destroy(camera);
    }
    if (module_loaded && camstream_camera_hal_unload_backend() != CAMSTREAM_CAMERA_STATUS_OK)
    {
        fputs("camstreamsrc test cleanup: HAL unload failed\n", stderr);
        passed = FALSE;
    }
    if (message != NULL)
    {
        gst_message_unref(message);
    }
    g_clear_error(&error);
    g_free(debug);
    if (held_mapped)
    {
        gst_buffer_unmap(observed.held, &held_map);
    }
    if (observed.held != NULL)
    {
        gst_buffer_unref(observed.held);
    }
    if (bus != NULL)
    {
        gst_object_unref(bus);
    }
    if (!elements_added)
    {
        if (source != NULL)
        {
            gst_object_unref(source);
        }
        if (sink != NULL)
        {
            gst_object_unref(sink);
        }
    }
    if (pipeline != NULL)
    {
        gst_object_unref(pipeline);
    }
    g_cond_clear(&observed.ready);
    g_mutex_clear(&observed.lock);
    if (!passed)
    {
        fputs("camstreamsrc test failure cleanup: complete\n", stderr);
    }
    return passed;
}

int main(int argc, char* argv[])
{
    if (argc != 4)
    {
        return 2;
    }
    gst_init(&argc, &argv);
    GError* error = NULL;
    GstPlugin* plugin = gst_plugin_load_file(argv[3], &error);
    if (plugin == NULL)
    {
        fprintf(stderr, "camstreamsrc plugin load failed: %s\n",
                error == NULL ? "unknown error" : error->message);
        g_clear_error(&error);
        return 1;
    }
    if (!run_session(argv[1], "simulated0", FALSE, FALSE, FALSE) ||
            !run_session(argv[1], "simulated0", FALSE, FALSE, FALSE) ||
            !run_session(argv[1], "simulated0", TRUE, TRUE, FALSE) ||
            !run_session(argv[2], "acquire-fail", TRUE, FALSE, FALSE) ||
            !run_session(argv[2], "release-fail", TRUE, FALSE, FALSE) ||
            !run_session(argv[2], "invalid-frame", TRUE, FALSE, FALSE) ||
            !run_session(argv[2], "padded", FALSE, FALSE, FALSE) ||
            !run_session(argv[2], "wait-timeout", FALSE, FALSE, TRUE))
    {
        gst_object_unref(plugin);
        gst_deinit();
        return 1;
    }
    gst_object_unref(plugin);
    gst_deinit();
    puts("camstreamsrc session, copy and fault regressions: PASS");
    return 0;
}
