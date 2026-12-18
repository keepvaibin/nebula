import { IcosahedronGeometry, Vector3 } from 'three';

// A star-candy sweet built in code: a once-subdivided icosahedron whose twelve corners are drawn
// out into short, blunt points. The faceted look comes from flat shading on the separate faces.
// Returned geometry is centred and fits a unit cube, like the model it replaced.
export function makeStarBitGeometry({ spike = 1.5, waist = 0.94 } = {}) {
  const geometry = new IcosahedronGeometry(1, 1);
  const position = geometry.getAttribute('position');
  const corners = new IcosahedronGeometry(1, 0).getAttribute('position');
  const isCorner = (x, y, z) => {
    for (let i = 0; i < corners.count; i++) {
      const dx = corners.getX(i) - x,
        dy = corners.getY(i) - y,
        dz = corners.getZ(i) - z;
      if (dx * dx + dy * dy + dz * dz < 1e-6) return true;
    }
    return false;
  };
  for (let i = 0; i < position.count; i++) {
    const x = position.getX(i),
      y = position.getY(i),
      z = position.getZ(i);
    const scale = isCorner(x, y, z) ? spike : waist;
    position.setXYZ(i, x * scale, y * scale, z * scale);
  }
  geometry.computeBoundingBox();
  const size = geometry.boundingBox.getSize(new Vector3());
  const fit = 1 / Math.max(size.x, size.y, size.z);
  geometry.center();
  geometry.scale(fit, fit, fit);
  geometry.computeVertexNormals();
  geometry.computeBoundingBox();
  geometry.computeBoundingSphere();
  return geometry;
}
