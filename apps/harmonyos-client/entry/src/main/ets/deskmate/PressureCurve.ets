import { evalPressureCurveRust, isRustCoreAvailable } from './RustCoreBridge';

export const PRESSURE_CURVE_STORAGE_KEY: string = 'deskMatePenPressureCurveConfig';
export const PRESSURE_CURVE_SCHEMA_VERSION: number = 1;

export const PRESSURE_CURVE_LUT_SEGMENTS: number = 256;
export const PRESSURE_CURVE_LUT_SIZE: number = PRESSURE_CURVE_LUT_SEGMENTS + 1;
export const PRESSURE_CURVE_MIN_X: number = 0.05;
export const PRESSURE_CURVE_MAX_X: number = 0.95;
export const PRESSURE_CURVE_MIN_Y: number = 0.0;
export const PRESSURE_CURVE_MAX_Y: number = 1.0;

const MAX_CONFIG_JSON_LEN: number = 4096;
const SOLVER_ITERATIONS: number = 30;

export type PressureCurveMode = 'soft' | 'linear' | 'firm' | 'custom';

export interface PressureCurveConfig {
  schemaVersion: number;
  mode: PressureCurveMode;
  x1: number;
  y1: number;
  x2: number;
  y2: number;
}

export interface PressureCurvePresetOption {
  mode: PressureCurveMode;
  label: string;
  subtitle: string;
}

export const PRESSURE_CURVE_PRESET_OPTIONS: Array<PressureCurvePresetOption> = [
  { mode: 'soft', label: '轻柔', subtitle: '轻压高响应' },
  { mode: 'linear', label: '线性', subtitle: '1:1 默认' },
  { mode: 'firm', label: '偏硬', subtitle: '重压可控' },
  { mode: 'custom', label: '自定义', subtitle: '贝塞尔曲线' }
];

function clamp01(value: number): number {
  if (!Number.isFinite(value)) {
    return 0;
  }
  return Math.min(1, Math.max(0, value));
}

export function clampControlX(value: number): number {
  if (!Number.isFinite(value)) {
    return 0.5;
  }
  return Math.min(PRESSURE_CURVE_MAX_X, Math.max(PRESSURE_CURVE_MIN_X, value));
}

export function clampControlY(value: number): number {
  if (!Number.isFinite(value)) {
    return 0.5;
  }
  return Math.min(PRESSURE_CURVE_MAX_Y, Math.max(PRESSURE_CURVE_MIN_Y, value));
}

function roundCoord(value: number): number {
  return Math.round(value * 10000) / 10000;
}

export function createPresetPressureCurveConfig(mode: PressureCurveMode): PressureCurveConfig {
  if (mode === 'soft') {
    return {
      schemaVersion: PRESSURE_CURVE_SCHEMA_VERSION,
      mode: 'soft',
      x1: 0.20,
      y1: 0.55,
      x2: 0.55,
      y2: 0.90
    };
  }
  if (mode === 'firm') {
    return {
      schemaVersion: PRESSURE_CURVE_SCHEMA_VERSION,
      mode: 'firm',
      x1: 0.45,
      y1: 0.10,
      x2: 0.80,
      y2: 0.45
    };
  }
  return {
    schemaVersion: PRESSURE_CURVE_SCHEMA_VERSION,
    mode: 'linear',
    x1: 0.33,
    y1: 0.33,
    x2: 0.67,
    y2: 0.67
  };
}

export function createDefaultPressureCurveConfig(): PressureCurveConfig {
  return createPresetPressureCurveConfig('linear');
}

export function createCustomPressureCurveConfig(
  x1: number,
  y1: number,
  x2: number,
  y2: number
): PressureCurveConfig {
  return {
    schemaVersion: PRESSURE_CURVE_SCHEMA_VERSION,
    mode: 'custom',
    x1: roundCoord(clampControlX(x1)),
    y1: roundCoord(clampControlY(y1)),
    x2: roundCoord(clampControlX(x2)),
    y2: roundCoord(clampControlY(y2))
  };
}

export function clonePressureCurveConfig(cfg: PressureCurveConfig): PressureCurveConfig {
  return {
    schemaVersion: cfg.schemaVersion,
    mode: cfg.mode,
    x1: cfg.x1,
    y1: cfg.y1,
    x2: cfg.x2,
    y2: cfg.y2
  };
}

export function isSamePressureCurveConfig(a: PressureCurveConfig, b: PressureCurveConfig): boolean {
  return a.mode === b.mode &&
    Math.abs(a.x1 - b.x1) < 5e-5 &&
    Math.abs(a.y1 - b.y1) < 5e-5 &&
    Math.abs(a.x2 - b.x2) < 5e-5 &&
    Math.abs(a.y2 - b.y2) < 5e-5;
}

export function pressureCurveModeLabel(mode: PressureCurveMode): string {
  if (mode === 'soft') {
    return '轻柔';
  }
  if (mode === 'firm') {
    return '偏硬';
  }
  if (mode === 'custom') {
    return '自定义';
  }
  return '线性';
}

export function pressureCurveModeDescription(mode: PressureCurveMode): string {
  if (mode === 'soft') {
    return '轻触即可输出较高压感，适合轻松起笔与柔边笔刷';
  }
  if (mode === 'firm') {
    return '需要更大下压力才达高压感，适合精细线稿与硬边控笔';
  }
  if (mode === 'custom') {
    return '自定义双控制点三次贝塞尔压感响应曲线';
  }
  return '输入与输出保持 1:1 线性对应，适合大多数绘画场景（默认）';
}

export function formatPressureCurveSummary(cfg: PressureCurveConfig): string {
  if (cfg.mode === 'linear') {
    return '线性（默认）· 1:1 直通';
  }
  return `${pressureCurveModeLabel(cfg.mode)} · P1(${cfg.x1.toFixed(2)}, ${cfg.y1.toFixed(2)}) P2(${cfg.x2.toFixed(2)}, ${cfg.y2.toFixed(2)})`;
}

export function serializePressureCurveConfig(cfg: PressureCurveConfig): string {
  const safe: PressureCurveConfig = cfg.mode === 'custom'
    ? createCustomPressureCurveConfig(cfg.x1, cfg.y1, cfg.x2, cfg.y2)
    : createPresetPressureCurveConfig(cfg.mode);
  return JSON.stringify(safe);
}

function isValidMode(value: string): boolean {
  return value === 'soft' || value === 'linear' || value === 'firm' || value === 'custom';
}

function isControlXInRange(value: number): boolean {
  return Number.isFinite(value) && value >= PRESSURE_CURVE_MIN_X && value <= PRESSURE_CURVE_MAX_X;
}

function isControlYInRange(value: number): boolean {
  return Number.isFinite(value) && value >= PRESSURE_CURVE_MIN_Y && value <= PRESSURE_CURVE_MAX_Y;
}

export function parsePressureCurveConfigJson(raw: string): PressureCurveConfig {
  if (raw === undefined || raw === null) {
    return createDefaultPressureCurveConfig();
  }
  const trimmed: string = raw.trim();
  if (trimmed.length === 0 || trimmed.length > MAX_CONFIG_JSON_LEN) {
    return createDefaultPressureCurveConfig();
  }
  try {
    const parsed: Object = JSON.parse(trimmed) as Object;
    if (parsed === null || typeof parsed !== 'object' || Array.isArray(parsed)) {
      return createDefaultPressureCurveConfig();
    }
    const obj: Record<string, Object> = parsed as Record<string, Object>;
    const schemaVerObj: Object | undefined = obj['schemaVersion'];
    if (typeof schemaVerObj !== 'number' || !Number.isInteger(schemaVerObj) ||
      schemaVerObj !== PRESSURE_CURVE_SCHEMA_VERSION) {
      return createDefaultPressureCurveConfig();
    }
    const modeObj: Object | undefined = obj['mode'];
    if (typeof modeObj !== 'string' || !isValidMode(modeObj)) {
      return createDefaultPressureCurveConfig();
    }
    const mode: PressureCurveMode = modeObj as PressureCurveMode;
    const x1Obj: Object | undefined = obj['x1'];
    const y1Obj: Object | undefined = obj['y1'];
    const x2Obj: Object | undefined = obj['x2'];
    const y2Obj: Object | undefined = obj['y2'];

    if (mode !== 'custom') {
      if ((x1Obj !== undefined && (typeof x1Obj !== 'number' || !isControlXInRange(x1Obj))) ||
        (y1Obj !== undefined && (typeof y1Obj !== 'number' || !isControlYInRange(y1Obj))) ||
        (x2Obj !== undefined && (typeof x2Obj !== 'number' || !isControlXInRange(x2Obj))) ||
        (y2Obj !== undefined && (typeof y2Obj !== 'number' || !isControlYInRange(y2Obj)))) {
        return createDefaultPressureCurveConfig();
      }
      return createPresetPressureCurveConfig(mode);
    }
    if (typeof x1Obj !== 'number' || typeof y1Obj !== 'number' ||
      typeof x2Obj !== 'number' || typeof y2Obj !== 'number') {
      return createDefaultPressureCurveConfig();
    }
    if (!isControlXInRange(x1Obj) || !isControlYInRange(y1Obj) ||
      !isControlXInRange(x2Obj) || !isControlYInRange(y2Obj)) {
      return createDefaultPressureCurveConfig();
    }
    return createCustomPressureCurveConfig(x1Obj, y1Obj, x2Obj, y2Obj);
  } catch (_err) {
    return createDefaultPressureCurveConfig();
  }
}

export function cubicBezier1D(p1: number, p2: number, t: number): number {
  const u: number = 1 - t;
  return 3 * u * u * t * p1 + 3 * u * t * t * p2 + t * t * t;
}

export function solveCubicBezierTForX(x1: number, x2: number, targetX: number): number {
  const x: number = clamp01(targetX);
  if (x <= 0) {
    return 0;
  }
  if (x >= 1) {
    return 1;
  }
  let lo: number = 0;
  let hi: number = 1;
  for (let i: number = 0; i < SOLVER_ITERATIONS; i++) {
    const mid: number = 0.5 * (lo + hi);
    if (cubicBezier1D(x1, x2, mid) < x) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return 0.5 * (lo + hi);
}

function pressureCurveModeCode(mode: PressureCurveMode): number {
  if (mode === 'soft') {
    return 0;
  }
  if (mode === 'firm') {
    return 2;
  }
  if (mode === 'custom') {
    return 3;
  }
  return 1;
}

export class PressureCurve {
  private config: PressureCurveConfig;
  private lut: Float64Array;
  private lutInitialized: boolean = false;

  constructor(config?: PressureCurveConfig) {
    this.lut = new Float64Array(PRESSURE_CURVE_LUT_SIZE);
    this.config = createDefaultPressureCurveConfig();
    this.setConfig(config !== undefined ? config : createDefaultPressureCurveConfig());
  }

  setConfig(config: PressureCurveConfig): void {
    const normalized: PressureCurveConfig = config.mode === 'custom'
      ? createCustomPressureCurveConfig(config.x1, config.y1, config.x2, config.y2)
      : createPresetPressureCurveConfig(config.mode);
    if (this.lutInitialized && isSamePressureCurveConfig(this.config, normalized)) {
      return;
    }
    this.config = normalized;
    this.rebuildLut();
    this.lutInitialized = true;
  }

  setConfigJson(rawJson: string): void {
    this.setConfig(parsePressureCurveConfigJson(rawJson));
  }

  getConfig(): PressureCurveConfig {
    return clonePressureCurveConfig(this.config);
  }

  private rebuildLut(): void {
    this.lut[0] = 0;
    this.lut[PRESSURE_CURVE_LUT_SEGMENTS] = 1;
    const isLinear: boolean = this.config.mode === 'linear';
    for (let i: number = 1; i < PRESSURE_CURVE_LUT_SEGMENTS; i++) {
      const targetX: number = i / PRESSURE_CURVE_LUT_SEGMENTS;
      if (isLinear) {
        this.lut[i] = targetX;
      } else {
        const t: number = solveCubicBezierTForX(this.config.x1, this.config.x2, targetX);
        this.lut[i] = clamp01(cubicBezier1D(this.config.y1, this.config.y2, t));
      }
    }
  }

  evaluate(rawPressure: number): number {
    const x: number = clamp01(rawPressure);
    if (x <= 0) {
      return 0;
    }
    if (x >= 1) {
      return 1;
    }
    if (this.config.mode === 'linear') {
      return x;
    }
    if (isRustCoreAvailable()) {
      const rustVal: number | undefined = evalPressureCurveRust(
        pressureCurveModeCode(this.config.mode),
        1.0,
        this.config.x1,
        this.config.y1,
        this.config.x2,
        this.config.y2,
        x
      );
      if (rustVal !== undefined) {
        return rustVal;
      }
    }
    const scaled: number = x * PRESSURE_CURVE_LUT_SEGMENTS;
    const idx: number = Math.min(PRESSURE_CURVE_LUT_SEGMENTS - 1, Math.max(0, Math.floor(scaled)));
    const frac: number = scaled - idx;
    const y0: number = this.lut[idx];
    const y1: number = this.lut[idx + 1];
    return clamp01(y0 + (y1 - y0) * frac);
  }
}
