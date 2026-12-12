import { Vector3 } from 'three';

// Each swarm of Star Bits circles a well: an unseen ball they fall towards and bounce off.
// A well is { center: Vector3, radius: number, index: number }.

// Reuse working vectors in the synchronous physics loop instead of allocating per bit/substep.
const contactNormal = new Vector3();
const inwardVector = new Vector3();
const outwardVector = new Vector3();
const tangentVector = new Vector3();

export function keepOutside(position, velocity, wells, padding = 0) {
  let contacts = 0;
  for (const well of wells) {
    const reach = well.radius + padding;
    const normal = contactNormal.copy(position).sub(well.center);
    const distance = normal.length();
    if (distance >= reach) continue;
    contacts++;
    if (distance < 1e-6) {
      if (velocity && velocity.lengthSq() > 1e-12) normal.copy(velocity).negate().normalize();
      else normal.set(0, 1, 0);
    } else normal.divideScalar(distance);
    position.copy(well.center).addScaledVector(normal, reach + 0.001);
    if (velocity) {
      const incoming = velocity.dot(normal);
      if (incoming < 0) velocity.addScaledVector(normal, -1.82 * incoming);
      const outgoing = velocity.dot(normal);
      if (outgoing < 0.8) velocity.addScaledVector(normal, 0.8 - outgoing);
    }
  }
  return contacts;
}

export function stepBit(bit, well, wells, dt) {
  if (!well) return;
  const inward = inwardVector.copy(well.center).sub(bit.mesh.position);
  const distance = Math.max(inward.length(), 0.01);
  inward.divideScalar(distance);
  const gravity = 1.05 + bit.speed * 0.35 + Math.max(0, distance - well.radius - 3.6) * 0.9;
  bit.velocity.addScaledVector(inward, gravity * dt);
  bit.mesh.position.addScaledVector(bit.velocity, dt);
  const contacts = keepOutside(bit.mesh.position, bit.velocity, wells, bit.scale * 0.65 + 0.08);
  if (contacts) {
    // Replenish broad, varied flight arcs rather than letting bits settle on the well.
    const outward = outwardVector.copy(bit.mesh.position).sub(well.center).normalize();
    const radial = bit.velocity.dot(outward),
      kick = 0.65 + bit.speed * 1.1;
    if (radial < kick) bit.velocity.addScaledVector(outward, kick - radial);
    const tangent = tangentVector.set(-outward.y, outward.x, Math.sin(bit.phase) * 0.6).normalize();
    const sideways = bit.velocity.dot(tangent),
      cruise = 0.8 + bit.speed * 1.4;
    if (sideways < cruise) bit.velocity.addScaledVector(tangent, (cruise - sideways) * 0.3);
  }
}

export function launchBit(bit, well) {
  if (!well) return;
  const normal = new Vector3(
    Math.cos(bit.phase),
    Math.sin(bit.phase),
    0.5 * Math.sin(bit.phase * 2),
  ).normalize();
  const radius = well.radius + bit.scale * 0.65 + 0.35 + (bit.radius % 2.1);
  bit.mesh.position.copy(well.center).addScaledVector(normal, radius);
  const tangent = new Vector3(-normal.y, normal.x, 0.3 * Math.cos(bit.phase)).normalize();
  bit.velocity
    .copy(tangent)
    .multiplyScalar(1.0 + bit.speed * 2)
    .addScaledVector(normal, 0.25 + bit.speed * 0.5);
  bit.home.copy(bit.mesh.position);
}
