import fs from "node:fs";

const [source, destination] = process.argv.slice(2);
if (!source || !destination) throw new Error("usage: prepare_kaykit_mixing.mjs <source.glb> <destination.glb>");

const bytes = fs.readFileSync(source);
const jsonLength = bytes.readUInt32LE(12);
const json = JSON.parse(bytes.subarray(20, 20 + jsonLength).toString().replace(/\0+$/, ""));
const jsonEnd = 20 + ((jsonLength + 3) & ~3);
const binLength = bytes.readUInt32LE(jsonEnd);
let bin = Buffer.from(bytes.subarray(jsonEnd + 8, jsonEnd + 8 + binLength));

const rootNode = json.nodes.findIndex((node) => node.name === "root");
const rigNode = json.nodes.findIndex((node) => node.name === "Rig");
if (rootNode < 0 || rigNode < 0) throw new Error("KayKit root/Rig nodes not found");

/* Detach authored root from Rig wrapper if not already detached (idempotent on derived GLB). */
if (json.nodes[rigNode].children) {
  json.nodes[rigNode].children = json.nodes[rigNode].children.filter((child) => child !== rootNode);
}
const sceneNodes = json.scenes[json.scene ?? 0].nodes;
if (!sceneNodes.includes(rootNode)) {
  sceneNodes.push(rootNode);
}
json.skins[0].skeleton = rootNode;

for (const animation of json.animations) {
  animation.channels = animation.channels.filter(
    (channel) => channel.target.path === "rotation" || (channel.target.node === rootNode && channel.target.path === "translation"),
  );
}

/* Column-major 4x4 float64 helpers for exact rest/bind-space transforms. */
function mat4Identity() {
  return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
}

function mat4Mul(a, b) {
  const out = new Array(16).fill(0);
  for (let col = 0; col < 4; ++col) {
    for (let row = 0; row < 4; ++row) {
      let sum = 0;
      for (let k = 0; k < 4; ++k) sum += a[k * 4 + row] * b[col * 4 + k];
      out[col * 4 + row] = sum;
    }
  }
  return out;
}

function mat4FromTrs(t, q, s) {
  const [tx, ty, tz] = t ?? [0, 0, 0];
  const [qx, qy, qz, qw] = q ?? [0, 0, 0, 1];
  const [sx, sy, sz] = s ?? [1, 1, 1];
  const xx = qx * qx, yy = qy * qy, zz = qz * qz;
  const xy = qx * qy, xz = qx * qz, yz = qy * qz;
  const wx = qw * qx, wy = qw * qy, wz = qw * qz;
  return [
    (1 - 2 * (yy + zz)) * sx, 2 * (xy + wz) * sx, 2 * (xz - wy) * sx, 0,
    2 * (xy - wz) * sy, (1 - 2 * (xx + zz)) * sy, 2 * (yz + wx) * sy, 0,
    2 * (xz + wy) * sz, 2 * (yz - wx) * sz, (1 - 2 * (xx + yy)) * sz, 0,
    tx, ty, tz, 1,
  ];
}

function mat4TransformPoint(m, p) {
  return [
    m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12],
    m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
    m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14],
  ];
}

function mat4TransformNormal(m, n) {
  const x = m[0] * n[0] + m[4] * n[1] + m[8] * n[2];
  const y = m[1] * n[0] + m[5] * n[1] + m[9] * n[2];
  const z = m[2] * n[0] + m[6] * n[1] + m[10] * n[2];
  const len = Math.hypot(x, y, z) || 1;
  return [x / len, y / len, z / len];
}

function readAccessorFloats(accIdx, comps) {
  const acc = json.accessors[accIdx];
  if (!acc || acc.componentType !== 5126 || acc.sparse || acc.bufferView === undefined || acc.count === 0) {
    throw new Error(`Unsupported accessor ${accIdx}`);
  }
  const bv = json.bufferViews[acc.bufferView];
  const base = (bv.byteOffset ?? 0) + (acc.byteOffset ?? 0);
  const stride = bv.byteStride ?? comps * 4;
  const out = [];
  for (let i = 0; i < acc.count; ++i) {
    const v = [];
    for (let c = 0; c < comps; ++c) v.push(bin.readFloatLE(base + i * stride + c * 4));
    out.push(v);
  }
  return out;
}

function appendBuffer(buf, target) {
  const pad = (4 - (bin.length & 3)) & 3;
  if (pad) bin = Buffer.concat([bin, Buffer.alloc(pad)]);
  const byteOffset = bin.length;
  bin = Buffer.concat([bin, buf]);
  const viewIdx = json.bufferViews.length;
  const view = { buffer: 0, byteOffset, byteLength: buf.length };
  if (target !== undefined) view.target = target;
  json.bufferViews.push(view);
  return viewIdx;
}

/* Add a second skin (skin 1, clothes: Knight_Helmet + Knight_Cape) over the exact
 * same 41-joint rig with reversed joint order and a non-identity mesh bind space C
 * (scale 1.25, Y rotation 20 deg, translation (+0.30, +0.25, -0.20)). */
if (json.skins.length === 1) {
  const parentOf = new Map();
  json.nodes.forEach((n, idx) => {
    for (const c of n.children ?? []) parentOf.set(c, idx);
  });
  function nodeWorldRest(idx) {
    const chain = [];
    for (let cur = idx; cur !== undefined; cur = parentOf.get(cur)) chain.push(cur);
    chain.reverse();
    let m = mat4Identity();
    for (const n of chain) {
      const node = json.nodes[n];
      if (node.matrix) {
        throw new Error(`Unsupported matrix transform on node ${node.name ?? n}`);
      }
      if (node.scale && (node.scale[0] <= 0 || node.scale[0] !== node.scale[1] || node.scale[1] !== node.scale[2])) {
        throw new Error(`Unsupported non-uniform or negative scale on node ${node.name ?? n}`);
      }
      m = mat4Mul(m, mat4FromTrs(node.translation, node.rotation, node.scale));
    }
    return m;
  }

  const skin0 = json.skins[0];
  const ib0 = readAccessorFloats(skin0.inverseBindMatrices, 16);
  const joints1 = [...skin0.joints].reverse();
  const jointNameToSkin1 = new Map();
  joints1.forEach((nodeIdx, p) => jointNameToSkin1.set(json.nodes[nodeIdx].name, p));

  const scaleC = 1.25;
  const theta = (20.0 * Math.PI) / 180.0;
  const cT = [0.3, 0.25, -0.2];
  const cQ = [0, Math.sin(theta * 0.5), 0, Math.cos(theta * 0.5)];
  const matC = mat4FromTrs(cT, cQ, [scaleC, scaleC, scaleC]);
  const invC = mat4Mul(
    mat4FromTrs([0, 0, 0], [0, -Math.sin(theta * 0.5), 0, Math.cos(theta * 0.5)], [1 / scaleC, 1 / scaleC, 1 / scaleC]),
    mat4FromTrs([-cT[0], -cT[1], -cT[2]], [0, 0, 0, 1], [1, 1, 1]),
  );

  const ib1Buf = Buffer.alloc(joints1.length * 64);
  for (let p = 0; p < joints1.length; ++p) {
    const srcIdx = joints1.length - 1 - p;
    const m = mat4Mul(ib0[srcIdx], matC);
    for (let k = 0; k < 16; ++k) ib1Buf.writeFloatLE(m[k], p * 64 + k * 4);
  }
  const ib1View = appendBuffer(ib1Buf);
  const ib1Acc = json.accessors.length;
  json.accessors.push({ bufferView: ib1View, componentType: 5126, count: joints1.length, type: "MAT4" });

  const skin1Idx = json.skins.length;
  json.skins.push({ name: "Rig_Clothes", inverseBindMatrices: ib1Acc, skeleton: rootNode, joints: joints1 });

  const pHead = jointNameToSkin1.get("head");
  const pChest = jointNameToSkin1.get("chest");
  const pSpine = jointNameToSkin1.get("spine");
  const pHips = jointNameToSkin1.get("hips");
  if ([pHead, pChest, pSpine, pHips].some((v) => v === undefined)) throw new Error("Missing expected KayKit joints");

  for (const garmentName of ["Knight_Helmet", "Knight_Cape"]) {
    const nodeIdx = json.nodes.findIndex((n) => n.name === garmentName);
    if (nodeIdx < 0) throw new Error(`Missing node ${garmentName}`);
    const node = json.nodes[nodeIdx];
    const worldRest = nodeWorldRest(nodeIdx);
    const prim = json.meshes[node.mesh].primitives[0];
    const pos = readAccessorFloats(prim.attributes.POSITION, 3);
    const norm = readAccessorFloats(prim.attributes.NORMAL, 3);
    const count = pos.length;

    const newPos = Buffer.alloc(count * 12);
    const newNorm = Buffer.alloc(count * 12);
    const newJoints = Buffer.alloc(count * 4);
    const newWeights = Buffer.alloc(count * 16);
    const posMin = [Infinity, Infinity, Infinity];
    const posMax = [-Infinity, -Infinity, -Infinity];

    for (let i = 0; i < count; ++i) {
      const pSkel = mat4TransformPoint(worldRest, pos[i]);
      const pMesh = mat4TransformPoint(invC, pSkel);
      const nSkel = mat4TransformNormal(worldRest, norm[i]);
      const nMesh = mat4TransformNormal(invC, nSkel);
      for (let c = 0; c < 3; ++c) {
        newPos.writeFloatLE(pMesh[c], i * 12 + c * 4);
        newNorm.writeFloatLE(nMesh[c], i * 12 + c * 4);
        if (pMesh[c] < posMin[c]) posMin[c] = pMesh[c];
        if (pMesh[c] > posMax[c]) posMax[c] = pMesh[c];
      }
      let j0 = pHead, j1 = 0, w0 = 1.0, w1 = 0.0;
      if (garmentName === "Knight_Cape") {
        const y = pos[i][1];
        if (y >= -0.2) {
          j0 = pChest; w0 = 1.0; j1 = 0; w1 = 0.0;
        } else if (y >= -0.7) {
          const t = (-0.2 - y) / 0.5;
          j0 = pChest; w0 = 1.0 - t; j1 = pSpine; w1 = t;
        } else {
          const t = Math.min(1.0, (-0.7 - y) / 0.45);
          j0 = pSpine; w0 = 1.0 - t; j1 = pHips; w1 = t;
        }
      }
      newJoints.writeUInt8(j0, i * 4 + 0);
      newJoints.writeUInt8(j1, i * 4 + 1);
      newJoints.writeUInt8(0, i * 4 + 2);
      newJoints.writeUInt8(0, i * 4 + 3);
      newWeights.writeFloatLE(w0, i * 16 + 0);
      newWeights.writeFloatLE(w1, i * 16 + 4);
      newWeights.writeFloatLE(0, i * 16 + 8);
      newWeights.writeFloatLE(0, i * 16 + 12);
    }

    const posView = appendBuffer(newPos, 34962);
    const normView = appendBuffer(newNorm, 34962);
    const jView = appendBuffer(newJoints, 34962);
    const wView = appendBuffer(newWeights, 34962);

    const posAcc = json.accessors.length;
    json.accessors.push({ bufferView: posView, componentType: 5126, count, type: "VEC3", min: posMin, max: posMax });
    const normAcc = json.accessors.length;
    json.accessors.push({ bufferView: normView, componentType: 5126, count, type: "VEC3" });
    const jAcc = json.accessors.length;
    json.accessors.push({ bufferView: jView, componentType: 5121, count, type: "VEC4" });
    const wAcc = json.accessors.length;
    json.accessors.push({ bufferView: wView, componentType: 5126, count, type: "VEC4" });

    prim.attributes.POSITION = posAcc;
    prim.attributes.NORMAL = normAcc;
    prim.attributes.JOINTS_0 = jAcc;
    prim.attributes.WEIGHTS_0 = wAcc;

    const oldParent = parentOf.get(nodeIdx);
    if (oldParent !== undefined && json.nodes[oldParent].children) {
      json.nodes[oldParent].children = json.nodes[oldParent].children.filter((c) => c !== nodeIdx);
    }
    delete node.translation;
    delete node.rotation;
    delete node.scale;
    node.skin = skin1Idx;
    json.nodes[rigNode].children ??= [];
    if (!json.nodes[rigNode].children.includes(nodeIdx)) {
      json.nodes[rigNode].children.push(nodeIdx);
    }
  }
  json.buffers[0].byteLength = bin.length;
}

const gen = json.asset?.generator ?? "";
if (!gen.includes("Neotolis mixing showcase")) {
  json.asset.generator = gen ? `${gen}; Neotolis mixing showcase: rotation-only joints, detached root, two skins` : "Neotolis mixing showcase: rotation-only joints, detached root, two skins";
} else if (!gen.includes("two skins")) {
  json.asset.generator = `${gen}, two skins`;
}

const encoded = Buffer.from(JSON.stringify(json));
const paddedJsonLength = (encoded.length + 3) & ~3;
const paddedBinLength = (bin.length + 3) & ~3;
const totalLength = 12 + 8 + paddedJsonLength + 8 + paddedBinLength;
const output = Buffer.alloc(totalLength, 0x00);
output.fill(0x20, 20, 20 + paddedJsonLength);
output.writeUInt32LE(0x46546c67, 0);
output.writeUInt32LE(2, 4);
output.writeUInt32LE(totalLength, 8);
output.writeUInt32LE(paddedJsonLength, 12);
output.writeUInt32LE(0x4e4f534a, 16);
encoded.copy(output, 20);
const binHeader = 20 + paddedJsonLength;
output.writeUInt32LE(paddedBinLength, binHeader);
output.writeUInt32LE(0x004e4942, binHeader + 4);
bin.copy(output, binHeader + 8);
fs.writeFileSync(destination, output);
