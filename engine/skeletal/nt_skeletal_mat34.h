#ifndef NT_SKELETAL_MAT34_H
#define NT_SKELETAL_MAT34_H

/* Affine 3x4, column-vector convention, rows [m_r0 m_r1 m_r2 m_r3]:
 * r[i][3] is translation. Preserves the shear that hierarchical TRS produces. */
typedef struct {
    float r[3][4];
} nt_skeletal_mat34_t;

/* C++ spells these differently and GCC rejects the C keywords there; the ABI is
 * pinned by the C build every consumer shares. */
#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_mat34_t) == 48, "pose ABI: nt_skeletal_mat34_t is 48 bytes");
_Static_assert(_Alignof(nt_skeletal_mat34_t) == 4, "pose ABI: mat34 alignment 4");
#endif

#endif /* NT_SKELETAL_MAT34_H */
