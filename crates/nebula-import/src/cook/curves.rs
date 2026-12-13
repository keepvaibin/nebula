//! Curved surfaces moved to `pn_aen` (audit 02 §11): one refinement over the whole model, its places welded in bind space,
//! one tolerance a model, PN-AEN edges with quadratic normals, a conforming pattern and a model-wide edge map, so no
//! crack opens where groups, shapes or joints meet. The per-group Phong refiner that was here cracked surfaces along
//! group seams (CS-01/CS-05/CS-08 in the audit's census) and is gone; the module stays only because the module list is
//! not this change's to edit.
