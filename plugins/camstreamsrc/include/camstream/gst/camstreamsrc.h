#ifndef CAMSTREAM_GST_CAMSTREAMSRC_H
#define CAMSTREAM_GST_CAMSTREAMSRC_H

#include <camstream/camera/camera_hal.h>
#include <gst/base/gstpushsrc.h>

G_BEGIN_DECLS

#define CAMSTREAM_TYPE_SRC (camstream_src_get_type())
G_DECLARE_FINAL_TYPE(CamstreamSrc, camstream_src, CAMSTREAM, SRC, GstPushSrc)

/**
 * @brief Binds a borrowed HAL camera and copies its backend-confirmed active configuration.
 *
 * The session owner starts HAL before the source enters PAUSED, and stops/destroys HAL only after
 * the pipeline reaches NULL and any pending release is resolved. The owner serializes its HAL calls
 * with source activity. Call only while the source is stopped. Passing NULL for both arguments
 * unbinds a quiescent source; an unresolved release prevents unbinding so the borrowed camera
 * remains available for cleanup. The active mode must be ABI v1 YUYV with even, representable
 * dimensions and a positive rational frame rate; the source publishes copied GstBuffer storage only
 * after successful HAL token release.
 * @param[in,out] source Source whose binding is changed; the owner keeps it alive through unbind.
 * @param[in] camera Borrowed HAL instance, or NULL to unbind. The owner retains its module
 * reference.
 * @param[in] active Driver-confirmed mode copied by value, or NULL together with camera to unbind.
 * @return TRUE when bound or unbound; FALSE for invalid arguments or mode, caps allocation failure,
 * an already-bound/active source or unresolved frame ownership. Failure leaves the prior binding.
 */
gboolean camstream_src_bind(CamstreamSrc* source, camstream_camera* camera,
        const camstream_camera_stream_config_v1* active);

/** @brief Closes source admission before the owner transitions the pipeline toward NULL.
 * @param[in,out] source Bound source; this call performs no HAL operation and is safe to repeat.
 */
void camstream_src_request_stop(CamstreamSrc* source);

/** @brief Retries a failed frame release after the pipeline is stopped and capture is quiescent.
 * @param[in,out] source Source whose pending HAL token is retained. The session keeps the borrowed
 * camera and backend module alive until release succeeds or final cleanup resolves ownership.
 * @return TRUE when the bound, stopped source has no pending token; FALSE if unbound, active or HAL
 * release still fails. A failed release retains the token for another serialized attempt.
 */
gboolean camstream_src_retry_pending_release(CamstreamSrc* source);

#ifdef CAMSTREAM_SOURCE_TESTING
/** @brief Host fault-injection seam; affects the next acquired frame only.
 * @param[in,out] source Source used by the test; the flag is consumed under its state lock.
 */
void camstream_src_test_fail_allocation_once(CamstreamSrc* source);
#endif

G_END_DECLS

#endif
