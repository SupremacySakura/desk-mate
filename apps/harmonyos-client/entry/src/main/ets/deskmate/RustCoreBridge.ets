import native from 'libdeskmate_device.so';

interface ValidatePromptDataDto {
  result?: string;
}

interface ValidatePromptEnvelopeDto {
  ok?: boolean;
  data?: ValidatePromptDataDto;
}

let cachedRustCoreAvailable: boolean | undefined = undefined;

export function isRustCoreAvailable(): boolean {
  if (cachedRustCoreAvailable !== undefined) {
    return cachedRustCoreAvailable;
  }
  try {
    const available: boolean = native.isRustCoreAvailable() === true;
    cachedRustCoreAvailable = available;
    return available;
  } catch (_err) {
    cachedRustCoreAvailable = false;
    return false;
  }
}

export function evalPressureCurveRust(
  mode: number,
  gamma: number,
  p0: number,
  p1: number,
  p2: number,
  p3: number,
  raw: number
): number | undefined {
  if (!isRustCoreAvailable()) {
    return undefined;
  }
  try {
    const out: number = native.evalPressureCurveRust(mode, gamma, p0, p1, p2, p3, raw);
    if (!Number.isFinite(out)) {
      return undefined;
    }
    return Math.min(1, Math.max(0, out));
  } catch (_err) {
    return undefined;
  }
}

export function invokeMobileCoreJson(op: string, reqJson: string): string {
  if (!isRustCoreAvailable()) {
    return '';
  }
  try {
    return native.invokeMobileCoreJson(op, reqJson);
  } catch (_err) {
    return '';
  }
}

export function validatePromptTextViaRust(text: string): string {
  const rawEnvelope: string = invokeMobileCoreJson(
    'vibe_coding.validate_prompt',
    JSON.stringify({ text: text })
  );
  if (rawEnvelope.length === 0) {
    return '';
  }
  try {
    const parsed: Object = JSON.parse(rawEnvelope) as Object;
    if (parsed === null || typeof parsed !== 'object') {
      return '';
    }
    const env: ValidatePromptEnvelopeDto = parsed as ValidatePromptEnvelopeDto;
    if (env.ok !== true || env.data === undefined || env.data === null) {
      return '';
    }
    const res: string | undefined = env.data.result;
    if (res === 'valid' || res === 'empty' || res === 'too_long') {
      return res;
    }
    return '';
  } catch (_err) {
    return '';
  }
}
