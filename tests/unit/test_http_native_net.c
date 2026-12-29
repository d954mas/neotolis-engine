/* Real-network (loopback) acceptance for the native (libcurl) nt_http backend.
 *
 * Under ctest, tests/tools/run_http_net_test.py starts the echo server around the
 * exe. Manual run:
 *   python tests/tools/http_echo_server.py           (port 8124)
 *   build/tests/<preset>/test_http_native_net
 * Base URL override: NT_HTTP_TEST_BASE (default http://127.0.0.1:8124). */

/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static void net_sleep_ms(unsigned ms) { Sleep(ms); }
#else
#include <time.h>
static void net_sleep_ms(unsigned ms) {
    struct timespec ts = {.tv_sec = ms / 1000U, .tv_nsec = (long)(ms % 1000U) * 1000000L};
    nanosleep(&ts, NULL);
}
#endif

/* clang-format off */
#include "http/nt_http.h"
#include "resource/nt_resource.h"
#include "time/nt_time.h"
#include "unity.h"
#include "test_helpers/nt_test_pack.h"
/* clang-format on */

static char s_url[512];

static const char *base_url(void) {
    const char *env = getenv("NT_HTTP_TEST_BASE"); /* NOLINT(concurrency-mt-unsafe) — single-threaded test */
    return env != NULL ? env : "http://127.0.0.1:8124";
}

static const char *make_url(const char *path) {
    (void)snprintf(s_url, sizeof(s_url), "%s%s", base_url(), path);
    return s_url;
}

/* Pumps until the request leaves PENDING/DOWNLOADING or ~10 s pass. */
static nt_http_state_t pump_to_completion(nt_http_request_t req) {
    for (int i = 0; i < 1000; i++) {
        nt_http_update();
        nt_http_state_t st = nt_http_state(req);
        if (st == NT_HTTP_STATE_DONE || st == NT_HTTP_STATE_FAILED) {
            return st;
        }
        net_sleep_ms(10);
    }
    return nt_http_state(req);
}

void setUp(void) { TEST_ASSERT_EQUAL(NT_OK, nt_http_init()); }

void tearDown(void) { nt_http_shutdown(); }

/* ---- Tests ---- */

static void test_get_hello(void) {
    nt_http_request_t req = nt_http_request(make_url("/hello"));
    TEST_ASSERT_NOT_EQUAL(0, req.id);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));

    const char *headers = nt_http_response_headers(req);
    TEST_ASSERT_NOT_NULL(headers);
    TEST_ASSERT_NOT_NULL(strstr(headers, "x-nt-server: echo"));
    TEST_ASSERT_NOT_NULL(strstr(headers, "content-type: text/plain"));

    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("hello-neotolis"), size);
    TEST_ASSERT_EQUAL(0, memcmp(data, "hello-neotolis", size));
    free(data);

    /* Progress settles on the decoded size once DONE; a second take is NULL/0 */
    uint32_t received = 0;
    uint32_t total = 0;
    nt_http_progress(req, &received, &total);
    TEST_ASSERT_EQUAL((int32_t)size, (int32_t)received);
    TEST_ASSERT_EQUAL((int32_t)size, (int32_t)total);
    uint32_t size2 = 999;
    TEST_ASSERT_NULL(nt_http_take_data(req, &size2));
    TEST_ASSERT_EQUAL(0, size2);
    nt_http_free(req);
}

static void test_post_echo_binary_body(void) {
    uint8_t body[300];
    for (uint32_t i = 0; i < sizeof(body); i++) {
        body[i] = (uint8_t)(i * 7U); /* includes 0x00 bytes — catches string-truncating paths */
    }
    const char *hdrs[] = {"X-NT-Test", "neotolis"};
    nt_http_options_t opts = {
        .method = "POST",
        .body = body,
        .body_size = (uint32_t)sizeof(body),
        .content_type = "application/json",
        .headers = hdrs,
        .header_count = 1,
    };
    nt_http_request_t req = nt_http_request_ex(make_url("/echo"), &opts);
    TEST_ASSERT_NOT_EQUAL(0, req.id);
    /* The module copied the body at call time — clobber the caller's buffer */
    memset(body, 0xAA, sizeof(body));

    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));

    const char *headers = nt_http_response_headers(req);
    TEST_ASSERT_NOT_NULL(headers);
    TEST_ASSERT_NOT_NULL(strstr(headers, "x-echo-content-type: application/json"));
    TEST_ASSERT_NOT_NULL(strstr(headers, "x-echo-x-nt-test: neotolis"));
    /* Compression negotiated like fetch() does (decoding proven by test_gzip_decoded) */
    TEST_ASSERT_NOT_NULL(strstr(headers, "x-echo-accept-encoding: "));
    TEST_ASSERT_NOT_NULL(strstr(headers, "gzip"));

    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(300, (int32_t)size);
    for (uint32_t i = 0; i < size; i++) {
        TEST_ASSERT_EQUAL((uint8_t)(i * 7U), data[i]);
    }
    free(data);
    nt_http_free(req);
}

static void test_non_2xx_is_done_with_status(void) {
    nt_http_request_t req = nt_http_request(make_url("/status404"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(404, nt_http_status(req));

    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("missing"), size);
    free(data);
    nt_http_free(req);
}

/* Documented native contract (CURLFOLLOW_OBEYCODE): 301/302 re-issue as GET any
 * request CARRYING A BODY (POSTFIELDS = curl POST mode, so PUT+body demotes too;
 * bodiless custom verbs keep their verb). Browsers preserve PUT with its body on
 * 301/302 — divergence documented in the spec. */
static void test_put_301_reissued_as_get(void) {
    uint8_t body[64];
    for (uint32_t i = 0; i < sizeof(body); i++) {
        body[i] = (uint8_t)(i + 1U);
    }
    nt_http_options_t opts = {.method = "PUT", .body = body, .body_size = (uint32_t)sizeof(body)};
    nt_http_request_t req = nt_http_request_ex(make_url("/r301hello"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));

    /* /hello301 answers only a bodiless GET — reaching it proves the re-issue */
    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("hello-neotolis"), size);
    free(data);
    nt_http_free(req);
}

/* RFC redirect semantics: a POST answered with 301 is retried as a bodiless GET */
static void test_post_301_becomes_get(void) {
    uint8_t body[4] = {1, 2, 3, 4};
    nt_http_options_t opts = {.method = "POST", .body = body, .body_size = (uint32_t)sizeof(body)};
    nt_http_request_t req = nt_http_request_ex(make_url("/r301hello"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));

    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("hello-neotolis"), size);
    TEST_ASSERT_EQUAL(0, memcmp(data, "hello-neotolis", size));
    free(data);
    nt_http_free(req);
}

/* Bodiless POST must send POST + Content-Length: 0, and a lowercase standard
 * method must be normalized (the python server dispatches on the exact wire verb:
 * "post" would 501). */
static void test_bodiless_lowercase_post(void) {
    nt_http_options_t opts = {.method = "post"};
    nt_http_request_t req = nt_http_request_ex(make_url("/echo"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));
    /* The wire really carried Content-Length: 0 (echoed back) — not just no 411 */
    const char *headers = nt_http_response_headers(req);
    TEST_ASSERT_NOT_NULL(headers);
    TEST_ASSERT_NOT_NULL(strstr(headers, "x-echo-content-length: 0"));
    nt_http_free(req);
}

/* Content-Encoding: gzip must arrive DECODED — parity with fetch() (an ntpack served
 * compressed would otherwise fail its magic check on native only) */
static void test_gzip_decoded(void) {
    nt_http_request_t req = nt_http_request(make_url("/gzip"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));

    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("gzip-payload-neotolis") * 8, size);
    TEST_ASSERT_EQUAL(0, memcmp(data, "gzip-payload-neotolis", strlen("gzip-payload-neotolis")));
    free(data);
    nt_http_free(req);
}

static void test_timeout_fails(void) {
    nt_http_options_t opts = {.timeout_ms = 300};
    nt_http_request_t req = nt_http_request_ex(make_url("/slow"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    nt_http_free(req);
}

static void test_idle_timeout_fails_before_headers(void) {
    nt_http_options_t opts = {.idle_timeout_ms = 500};
    double start = nt_time_now();
    nt_http_request_t req = nt_http_request_ex(make_url("/slow"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    TEST_ASSERT_TRUE(nt_time_now() - start < 2.0); /* /slow answers after 5 s */
    nt_http_free(req);
}

static void test_idle_timeout_failure_cancels_transfer(void) {
    /* /latebody resumes 1 s after its first bytes: an uncancelled transfer would finish DONE */
    nt_http_options_t opts = {.idle_timeout_ms = 100};
    nt_http_request_t req = nt_http_request_ex(make_url("/latebody"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    uint32_t received = 0;
    nt_http_progress(req, &received, NULL);
    TEST_ASSERT_GREATER_THAN(0, received); /* failed after body bytes, not before headers */
    for (int i = 0; i < 150; i++) {
        nt_http_update();
        net_sleep_ms(10);
    }
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, nt_http_state(req));
    nt_http_free(req);
}

static void test_idle_timeout_tracks_body_progress(void) {
    nt_http_options_t opts = {.idle_timeout_ms = 500};
    nt_http_request_t req = nt_http_request_ex(make_url("/drip"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    net_sleep_ms(600); /* a finished request is never judged idle */
    nt_http_update();
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, nt_http_state(req));
    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_EQUAL(6, size);
    TEST_ASSERT_EQUAL_MEMORY("abcdef", data, size);
    free(data);
    nt_http_free(req);
}

static void test_idle_timeout_tracks_compressed_wire_progress(void) {
    nt_http_options_t opts = {.idle_timeout_ms = 500};
    nt_http_request_t req = nt_http_request_ex(make_url("/gzipdrip"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(strlen("gzip-payload-neotolis") * 8, size);
    free(data);
    nt_http_free(req);
}

static void test_idle_timeout_keeps_body_that_arrived_during_pump_pause(void) {
    nt_http_options_t opts = {.idle_timeout_ms = 250};
    nt_http_request_t req = nt_http_request_ex(make_url("/latebody"), &opts);
    uint32_t received = 0;
    for (int i = 0; i < 100 && received == 0; i++) {
        nt_http_update();
        nt_http_progress(req, &received, NULL);
        net_sleep_ms(10);
    }
    TEST_ASSERT_GREATER_THAN(0, received);
    net_sleep_ms(1500);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(req, &size);
    TEST_ASSERT_EQUAL(6, size);
    TEST_ASSERT_EQUAL_MEMORY("abcdef", data, size);
    free(data);
    nt_http_free(req);
}

static void test_connection_refused_fails(void) {
    /* Port 1 is reliably closed on loopback */
    nt_http_request_t req = nt_http_request("http://127.0.0.1:1/nope");
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    TEST_ASSERT_EQUAL(0, nt_http_status(req));
    nt_http_free(req);
}

static void test_cancel_in_flight(void) {
    nt_http_request_t req = nt_http_request(make_url("/slow"));
    TEST_ASSERT_NOT_EQUAL(0, req.id);
    nt_http_update();
    nt_http_free(req); /* cancels the transfer; slot reusable */

    nt_http_request_t again = nt_http_request(make_url("/hello"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(again));
    nt_http_free(again);
}

/* Transport truncation (Content-Length mismatch + close) must FAIL, never publish
 * a short body as DONE. NOTE: a CORRUPT gzip stream that still satisfies its
 * Content-Length is tolerated by curl (partial decoded bytes, DONE) — inherent
 * divergence from browsers, documented in the spec. */
static void test_truncated_body_fails(void) {
    nt_http_request_t req = nt_http_request(make_url("/truncated"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));
    nt_http_free(req);
}

/* Empty 200 body: DONE with take_data NULL/0 — canonical on both backends */
static void test_empty_body_done(void) {
    nt_http_request_t req = nt_http_request(make_url("/empty"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));
    uint32_t size = 999;
    TEST_ASSERT_NULL(nt_http_take_data(req, &size));
    TEST_ASSERT_EQUAL(0, size);
    nt_http_free(req);
}

/* Divergence pin: web resolves relative URLs against the page origin; native has
 * no base URL — the request must FAIL, not guess */
static void test_relative_url_fails(void) {
    nt_http_request_t req = nt_http_request("/no-base-url");
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    nt_http_free(req);
}

/* MAXREDIRS: a redirect loop must FAIL, not spin */
static void test_redirect_loop_fails(void) {
    nt_http_request_t req = nt_http_request(make_url("/loop"));
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    nt_http_free(req);
}

/* Documented contract: a FAILED request may still carry a status (timeout mid-body) */
static void test_timeout_mid_body_keeps_status(void) {
    nt_http_options_t opts = {.timeout_ms = 300};
    nt_http_request_t req = nt_http_request_ex(make_url("/slowbody"), &opts);
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_FAILED, pump_to_completion(req));
    TEST_ASSERT_EQUAL(200, nt_http_status(req));
    nt_http_free(req);
}

/* Fires NT_HTTP_MAX_REQUESTS overlapping /peer requests and records the number
 * the server gave the connection each one arrived on. */
static void peer_burst(unsigned connections[NT_HTTP_MAX_REQUESTS]) {
    nt_http_request_t reqs[NT_HTTP_MAX_REQUESTS];
    for (int i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        reqs[i] = nt_http_request(make_url("/peer"));
        TEST_ASSERT_NOT_EQUAL(0, reqs[i].id);
    }
    for (int i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(reqs[i]));
        uint32_t size = 0;
        uint8_t *data = nt_http_take_data(reqs[i], &size);
        TEST_ASSERT_NOT_NULL(data);
        TEST_ASSERT_GREATER_THAN(0, size);
        char text[16] = {0};
        TEST_ASSERT_LESS_THAN(sizeof(text), size);
        memcpy(text, data, size);
        free(data);
        connections[i] = (unsigned)strtoul(text, NULL, 10);
        TEST_ASSERT_NOT_EQUAL(0U, connections[i]);
        nt_http_free(reqs[i]);
    }
}

/* A burst's connections stay pooled when it ends: the next burst to the same
 * host must not reconnect. Pins that the pool keeps a whole burst's connections;
 * on https each reconnect it saves is a TCP and TLS setup. */
static void test_burst_reuses_previous_burst_connections(void) {
    unsigned first[NT_HTTP_MAX_REQUESTS];
    unsigned second[NT_HTTP_MAX_REQUESTS];
    peer_burst(first);
    /* Otherwise a pool smaller than the burst would pass unnoticed */
    for (int i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        for (int j = i + 1; j < NT_HTTP_MAX_REQUESTS; j++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(first[i], first[j], "the first burst shared a connection");
        }
    }
    peer_burst(second);
    for (int i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        bool reused = false;
        for (int j = 0; j < NT_HTTP_MAX_REQUESTS; j++) {
            reused = reused || second[i] == first[j];
        }
        TEST_ASSERT_TRUE_MESSAGE(reused, "a request of the second burst opened a new connection");
    }
}

/* Leaves the transfer in flight on purpose: tearDown's nt_http_shutdown must
 * cancel a live easy handle and clean up the multi without leaks or crashes */
static void test_shutdown_with_inflight(void) {
    nt_http_request_t req = nt_http_request(make_url("/slow"));
    TEST_ASSERT_NOT_EQUAL(0, req.id);
    nt_http_update();
}

/* ---- Packs over the network ---- */

static uint32_t s_textures_created;

static uint32_t count_activate(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    return ++s_textures_created;
}
static void ignore_deactivate(uint32_t handle) { (void)handle; }

static void pump_until_ready(nt_resource_t name) {
    for (int i = 0; i < 1000 && !nt_resource_is_ready(name); i++) {
        nt_http_update();
        nt_resource_step();
        net_sleep_ms(1);
    }
    TEST_ASSERT_TRUE(nt_resource_is_ready(name));
}

static void test_pack_opened_by_url_is_read_again_after_a_context_loss(void) {
    _Alignas(8) uint8_t pack[sizeof(NtPackHeader) + sizeof(NtAssetEntry) + NT_TEST_ASSET_PAYLOAD] = {0};
    *(NtPackHeader *)pack = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION, .asset_count = 1};
    *(NtAssetEntry *)(pack + sizeof(NtPackHeader)) = (NtAssetEntry){
        .resource_id = nt_hash64_str("rock").value,
        .asset_type = NT_ASSET_TEXTURE,
        .offset = (uint32_t)(sizeof(NtPackHeader) + sizeof(NtAssetEntry)),
        .size = NT_TEST_ASSET_PAYLOAD,
    };
    nt_test_seal_pack(pack, sizeof pack);
    const nt_http_request_t put = nt_http_request_ex(make_url("/stored"), &(nt_http_options_t){.method = "PUT", .body = pack, .body_size = sizeof pack});
    TEST_ASSERT_EQUAL(NT_HTTP_STATE_DONE, pump_to_completion(put));
    nt_http_free(put);

    nt_resource_init();
    nt_resource_register_type(NT_ASSET_TEXTURE, count_activate, ignore_deactivate);
    const nt_pack_t handle = nt_resource_open_url(make_url("/stored"), &(nt_resource_url_options_t){.max_attempts = 1, .retry_delay_ms = 1, .max_retry_delay_ms = 1});
    for (int i = 0; i < 1000 && nt_resource_pack_state(handle) == NT_PACK_STATE_LOADING; i++) {
        nt_http_update();
        nt_resource_step();
        net_sleep_ms(1);
    }
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(handle));
    nt_resource_assign_all(handle);
    nt_resource_close(handle);
    const nt_resource_t rock = nt_resource_declare(nt_hash64_str("rock"), NT_ASSET_TEXTURE);
    pump_until_ready(rock);
    nt_resource_restore_gpu();
    TEST_ASSERT_FALSE(nt_resource_is_ready(rock));
    pump_until_ready(rock);
    TEST_ASSERT_EQUAL_UINT32(2, s_textures_created);
    nt_resource_shutdown();
}

/* ---- Main ---- */

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_get_hello);
    RUN_TEST(test_post_echo_binary_body);
    RUN_TEST(test_non_2xx_is_done_with_status);
    RUN_TEST(test_put_301_reissued_as_get);
    RUN_TEST(test_post_301_becomes_get);
    RUN_TEST(test_bodiless_lowercase_post);
    RUN_TEST(test_gzip_decoded);
    RUN_TEST(test_truncated_body_fails);
    RUN_TEST(test_empty_body_done);
    RUN_TEST(test_relative_url_fails);
    RUN_TEST(test_redirect_loop_fails);
    RUN_TEST(test_timeout_fails);
    RUN_TEST(test_idle_timeout_fails_before_headers);
    RUN_TEST(test_idle_timeout_failure_cancels_transfer);
    RUN_TEST(test_idle_timeout_tracks_body_progress);
    RUN_TEST(test_idle_timeout_tracks_compressed_wire_progress);
    RUN_TEST(test_idle_timeout_keeps_body_that_arrived_during_pump_pause);
    RUN_TEST(test_timeout_mid_body_keeps_status);
    RUN_TEST(test_connection_refused_fails);
    RUN_TEST(test_cancel_in_flight);
    RUN_TEST(test_burst_reuses_previous_burst_connections);
    RUN_TEST(test_shutdown_with_inflight);
    RUN_TEST(test_pack_opened_by_url_is_read_again_after_a_context_loss);
    return UNITY_END();
}
