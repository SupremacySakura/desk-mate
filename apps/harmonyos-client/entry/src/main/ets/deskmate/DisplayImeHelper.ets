export const DISPLAY_IME_SENTINEL: string = '\u200B';

export interface DisplayImeChangeResult {
  kind: 'noop' | 'composing' | 'backspace' | 'commit';
  text: string;
  resetValue: string;
}

export function processDisplayImeChange(
  rawValue: string,
  hasPreviewText: boolean
): DisplayImeChangeResult {
  if (hasPreviewText) {
    return {
      kind: 'composing',
      text: '',
      resetValue: rawValue
    };
  }
  if (rawValue.length === 0) {
    return {
      kind: 'backspace',
      text: '',
      resetValue: DISPLAY_IME_SENTINEL
    };
  }
  const committed: string = rawValue.split(DISPLAY_IME_SENTINEL).join('');
  if (committed.length > 0) {
    return {
      kind: 'commit',
      text: committed,
      resetValue: DISPLAY_IME_SENTINEL
    };
  }
  return {
    kind: 'noop',
    text: '',
    resetValue: DISPLAY_IME_SENTINEL
  };
}

export interface DisplayImeSubmitResult {
  kind: 'ignore' | 'commit' | 'enter';
  text: string;
  resetValue: string;
}

export function processDisplayImeSubmit(
  rawValue: string,
  isComposing: boolean
): DisplayImeSubmitResult {
  if (isComposing) {
    return {
      kind: 'ignore',
      text: '',
      resetValue: rawValue
    };
  }
  const residual: string = rawValue.split(DISPLAY_IME_SENTINEL).join('');
  if (residual.length > 0) {
    return {
      kind: 'commit',
      text: residual,
      resetValue: DISPLAY_IME_SENTINEL
    };
  }
  return {
    kind: 'enter',
    text: '',
    resetValue: DISPLAY_IME_SENTINEL
  };
}

export interface DisplayImeHidStroke {
  usage: number;
  shift: boolean;
}

export interface DisplayImeAsciiFallback {
  strokes: Array<DisplayImeHidStroke>;
  hasNonAscii: boolean;
}

function mapAsciiCharToHid(ch: string): DisplayImeHidStroke | undefined {
  const code: number = ch.charCodeAt(0);
  if (code >= 0x61 && code <= 0x7A) {
    return { usage: 0x04 + (code - 0x61), shift: false };
  }
  if (code >= 0x41 && code <= 0x5A) {
    return { usage: 0x04 + (code - 0x41), shift: true };
  }
  if (code >= 0x31 && code <= 0x39) {
    return { usage: 0x1E + (code - 0x31), shift: false };
  }
  if (code === 0x30) {
    return { usage: 0x27, shift: false };
  }
  switch (ch) {
    case '\n':
    case '\r':
      return { usage: 0x28, shift: false };
    case '\t':
      return { usage: 0x2B, shift: false };
    case ' ':
      return { usage: 0x2C, shift: false };
    case '-':
      return { usage: 0x2D, shift: false };
    case '_':
      return { usage: 0x2D, shift: true };
    case '=':
      return { usage: 0x2E, shift: false };
    case '+':
      return { usage: 0x2E, shift: true };
    case '[':
      return { usage: 0x2F, shift: false };
    case '{':
      return { usage: 0x2F, shift: true };
    case ']':
      return { usage: 0x30, shift: false };
    case '}':
      return { usage: 0x30, shift: true };
    case '\\':
      return { usage: 0x31, shift: false };
    case '|':
      return { usage: 0x31, shift: true };
    case ';':
      return { usage: 0x33, shift: false };
    case ':':
      return { usage: 0x33, shift: true };
    case '\'':
      return { usage: 0x34, shift: false };
    case '"':
      return { usage: 0x34, shift: true };
    case '`':
      return { usage: 0x35, shift: false };
    case '~':
      return { usage: 0x35, shift: true };
    case ',':
      return { usage: 0x36, shift: false };
    case '<':
      return { usage: 0x36, shift: true };
    case '.':
      return { usage: 0x37, shift: false };
    case '>':
      return { usage: 0x37, shift: true };
    case '/':
      return { usage: 0x38, shift: false };
    case '?':
      return { usage: 0x38, shift: true };
    case '!':
      return { usage: 0x1E, shift: true };
    case '@':
      return { usage: 0x1F, shift: true };
    case '#':
      return { usage: 0x20, shift: true };
    case '$':
      return { usage: 0x21, shift: true };
    case '%':
      return { usage: 0x22, shift: true };
    case '^':
      return { usage: 0x23, shift: true };
    case '&':
      return { usage: 0x24, shift: true };
    case '*':
      return { usage: 0x25, shift: true };
    case '(':
      return { usage: 0x26, shift: true };
    case ')':
      return { usage: 0x27, shift: true };
    default:
      return undefined;
  }
}

export function mapTextToAsciiHidFallback(text: string): DisplayImeAsciiFallback {
  const strokes: Array<DisplayImeHidStroke> = [];
  let hasNonAscii: boolean = false;
  for (let i = 0; i < text.length; i++) {
    const ch: string = text.charAt(i);
    const code: number = ch.charCodeAt(0);
    if (code > 0x7F) {
      hasNonAscii = true;
      continue;
    }
    const mapped: DisplayImeHidStroke | undefined = mapAsciiCharToHid(ch);
    if (mapped !== undefined) {
      strokes.push(mapped);
    }
  }
  return {
    strokes: strokes,
    hasNonAscii: hasNonAscii
  };
}

export interface DisplayImeHidKeyEvent {
  usage: number;
  down: boolean;
  shiftActive: boolean;
}

export interface DisplayImeAsciiKeySequence {
  events: Array<DisplayImeHidKeyEvent>;
  hasNonAscii: boolean;
}

export function buildAsciiFallbackKeySequence(text: string): DisplayImeAsciiKeySequence {
  const fallback: DisplayImeAsciiFallback = mapTextToAsciiHidFallback(text);
  const events: Array<DisplayImeHidKeyEvent> = [];
  for (let i = 0; i < fallback.strokes.length; i++) {
    const stroke: DisplayImeHidStroke = fallback.strokes[i];
    if (stroke.shift) {
      events.push({ usage: 0xE1, down: true, shiftActive: true });
      events.push({ usage: stroke.usage, down: true, shiftActive: true });
      events.push({ usage: stroke.usage, down: false, shiftActive: true });
      events.push({ usage: 0xE1, down: false, shiftActive: false });
    } else {
      events.push({ usage: stroke.usage, down: true, shiftActive: false });
      events.push({ usage: stroke.usage, down: false, shiftActive: false });
    }
  }
  return {
    events: events,
    hasNonAscii: fallback.hasNonAscii
  };
}
