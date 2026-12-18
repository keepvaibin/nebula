import test from 'node:test';
import assert from 'node:assert/strict';
import { Vector3 } from 'three';
import { keepOutside, stepBit, launchBit } from '../star-physics.js';
import { makeStarBitGeometry } from '../star-bit-geometry.js';

const well = () => ({ center: new Vector3(0, -1, 0), radius: 2, index: 0 });
const bit = (position) => ({
  mesh: { position },
  home: new Vector3(),
  velocity: new Vector3(),
  scale: 0.2,
  speed: 0.2,
  phase: 0.7,
  radius: 3,
});

test('a bit clear of the well is left alone', () => {
  const position = new Vector3(0, 2, 0),
    velocity = new Vector3(0, -1, 0);
  assert.equal(keepOutside(position, velocity, [well()], 0.2), 0);
  assert.deepEqual(position.toArray(), [0, 2, 0]);
  assert.deepEqual(velocity.toArray(), [0, -1, 0]);
});

test('a bit inside the well is pushed to its surface and rebounds', () => {
  const w = well();
  const position = new Vector3(0, 0.5, 0),
    velocity = new Vector3(0, -2, 0);
  assert.equal(keepOutside(position, velocity, [w], 0.2), 1);
  assert(position.distanceTo(w.center) >= w.radius + 0.2);
  assert(velocity.y > 0);
});

test('a bit at the very centre is still pushed out', () => {
  const w = well();
  const position = w.center.clone();
  keepOutside(position, null, [w], 0.2);
  assert(position.distanceTo(w.center) >= w.radius + 0.2);
});

test('gravity keeps a bit circling without falling into or escaping the well', () => {
  const w = well();
  const b = bit(new Vector3());
  launchBit(b, w);
  let nearest = Infinity,
    farthest = 0;
  for (let frame = 0; frame < 2400; frame++) {
    stepBit(b, w, [w], 1 / 120);
    const distance = b.mesh.position.distanceTo(w.center);
    nearest = Math.min(nearest, distance);
    farthest = Math.max(farthest, distance);
  }
  assert(nearest >= w.radius + b.scale * 0.65 + 0.08 - 1e-5);
  assert(farthest < w.radius + 12);
});

test('the Star Bit is a centred, spiky sweet that fits a unit cube', () => {
  const geometry = makeStarBitGeometry();
  const box = geometry.boundingBox;
  const size = box.getSize(new Vector3());
  assert.ok(Math.abs(Math.max(size.x, size.y, size.z) - 1) < 1e-6);
  assert.ok(box.getCenter(new Vector3()).length() < 1e-6);
  assert.equal(geometry.getAttribute('position').count % 3, 0);
  assert.ok(geometry.getAttribute('normal'));
  // Points reach well past the body, so it reads as candy rather than a ball.
  const position = geometry.getAttribute('position');
  const lengths = Array.from({ length: position.count }, (_, i) =>
    Math.hypot(position.getX(i), position.getY(i), position.getZ(i)),
  );
  assert.ok(Math.max(...lengths) / Math.min(...lengths) > 1.4);
});
