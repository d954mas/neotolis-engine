#ifndef NT_BUILDER_ATLAS_TEST_H
#define NT_BUILDER_ATLAS_TEST_H

#include "nt_builder_atlas_geometry.h"

#include <stdbool.h>
#include <stdint.h>

// #region test_access
#ifdef NT_TEST_ACCESS
typedef struct {
    uint32_t selected_count;
    uint64_t slot_area2[NT_POLYGON_MAX_VERTICES + 1]; /* 0 = empty */
    Point2D selected_poly[NT_POLYGON_MAX_VERTICES];
    uint16_t selected_indices[NT_POLYGON_MAX_TRIANGLE_INDICES];
} NtAtlasFrontierTestResult;

void nt_atlas_test_frontier_evaluate(const Point2D *const *polygons, const uint32_t *counts, uint32_t candidate_count, const uint8_t *binary, uint32_t width, uint32_t height, uint32_t max_vertices,
                                     float max_added_area_percent, NtAtlasFrontierTestResult *out_result);
uint32_t nt_atlas_test_frontier_select_areas(const uint64_t *slot_area2, uint64_t opaque_area2, uint32_t max_vertices, float max_added_area_percent);
bool nt_atlas_test_merge_disjoint_components(uint8_t *binary, uint32_t width, uint32_t height, uint32_t *out_pass_count);
uint32_t nt_atlas_test_collect_transform_values(uint8_t mask, uint8_t out_values[8]);

/* Force the NEXT alias recorded anywhere in the process to this relative transform,
 * then disarm; 0xFF disables. Negative control for the per-alias coverage proof. */
void nt_atlas_test_force_alias_rel(uint8_t rel);

/* Thin wrappers over static helpers of nt_builder_atlas_vpack.c and nt_builder_atlas.c. */
bool nt_atlas_test_vpack_point_in_nfp(const int32_t *verts_xy, uint32_t vert_count, const uint16_t *ring_offsets, uint32_t ring_count, int32_t px, int32_t py);
void nt_atlas_test_extrude_edges(uint8_t *page, uint32_t page_w, uint32_t page_h, uint32_t px, uint32_t py, uint32_t sw, uint32_t sh, uint32_t extrude_count);
#endif
// #endregion

#endif
