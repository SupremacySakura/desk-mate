import { display } from '@kit.ArkUI';
import { STUDIO_GLYPHS, StudioGlyphDefinition } from './StudioGlyphData';
import { STUDIO_LOCAL_GLYPHS } from './StudioGlyphLocalData';

const DESIGN_VIEWBOX_SIZE: number = 24;
const SVG_TOKEN_PATTERN: RegExp =
  /[MmLlHhVvCcSsQqTtAaZz]|[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?/g;

function paramCountForCommand(command: string): number {
  const upper: string = command.toUpperCase();
  if (upper === 'H' || upper === 'V') {
    return 1;
  }
  if (upper === 'M' || upper === 'L' || upper === 'T') {
    return 2;
  }
  if (upper === 'S' || upper === 'Q') {
    return 4;
  }
  if (upper === 'C') {
    return 6;
  }
  if (upper === 'A') {
    return 7;
  }
  return 0;
}

function formatCoord(value: number): string {
  const rounded: number = Math.round(value * 1000) / 1000;
  if (Math.abs(rounded) < 0.0005) {
    return '0';
  }
  return `${rounded}`;
}

function isCommandLetter(token: string): boolean {
  if (token.length !== 1) {
    return false;
  }
  const code: number = token.charCodeAt(0);
  return (code >= 65 && code <= 90) || (code >= 97 && code <= 122);
}

function scaleSvgCommands(commands: string, scale: number): string {
  const tokens: Array<string> | null = commands.match(SVG_TOKEN_PATTERN);
  if (tokens === null || tokens.length === 0) {
    return commands;
  }
  const out: Array<string> = [];
  let currentCmd: string = '';
  let paramIndex: number = 0;
  for (let i: number = 0; i < tokens.length; i++) {
    const token: string = tokens[i];
    if (isCommandLetter(token)) {
      currentCmd = token;
      paramIndex = 0;
      out.push(token);
      continue;
    }
    const arity: number = paramCountForCommand(currentCmd);
    const posInGroup: number = arity > 0 ? (paramIndex % arity) : 0;
    paramIndex += 1;
    const isArcNonScaledParam: boolean =
      (currentCmd === 'A' || currentCmd === 'a') &&
      (posInGroup === 2 || posInGroup === 3 || posInGroup === 4);
    if (isArcNonScaledParam) {
      out.push(token);
    } else {
      const numericVal: number = Number(token);
      out.push(Number.isFinite(numericVal) ? formatCoord(numericVal * scale) : token);
    }
  }
  return out.join(' ');
}

@Component
export struct StudioGlyph {
  @Prop name: string = 'back';
  @Prop glyphSize: number = 18;
  @Prop color: ResourceColor = '#5A5A60';
  @Prop strokeWidth: number = 2.0;

  private definition(): StudioGlyphDefinition {
    const found: StudioGlyphDefinition | undefined =
      STUDIO_GLYPHS.find((glyph: StudioGlyphDefinition) => glyph.name === this.name);
    if (found !== undefined) {
      return found;
    }
    const localFound: StudioGlyphDefinition | undefined =
      STUDIO_LOCAL_GLYPHS.find((glyph: StudioGlyphDefinition) => glyph.name === this.name);
    if (localFound !== undefined) {
      return localFound;
    }
    const fallback: StudioGlyphDefinition | undefined =
      STUDIO_GLYPHS.find((glyph: StudioGlyphDefinition) => glyph.name === 'info');
    return fallback !== undefined ? fallback : STUDIO_GLYPHS[0];
  }

  private resolveSizePx(): number {
    const sizeVp: number = this.glyphSize > 0 ? this.glyphSize : DESIGN_VIEWBOX_SIZE;
    try {
      const px: number = this.getUIContext().vp2px(sizeVp);
      if (Number.isFinite(px) && px > 0) {
        return px;
      }
    } catch (error) {
      // Fallback to display density if UIContext is unavailable during early construction.
    }
    try {
      const density: number = display.getDefaultDisplaySync().densityPixels;
      if (Number.isFinite(density) && density > 0) {
        return sizeVp * density;
      }
    } catch (error) {
      // Fallback below when display query is unavailable.
    }
    return sizeVp * 3;
  }

  private scaledPath(commands: string): string {
    const scale: number = this.resolveSizePx() / DESIGN_VIEWBOX_SIZE;
    return scaleSvgCommands(commands, scale);
  }

  private strokeWidthVp(): number {
    const sizeVp: number = this.glyphSize > 0 ? this.glyphSize : DESIGN_VIEWBOX_SIZE;
    return (this.strokeWidth * sizeVp) / DESIGN_VIEWBOX_SIZE;
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      ForEach(this.definition().strokePaths, (commands: string, index: number) => {
        Path()
          .width(this.glyphSize)
          .height(this.glyphSize)
          .commands(this.scaledPath(commands))
          .fill(Color.Transparent)
          .stroke(this.color)
          .strokeWidth(this.strokeWidthVp())
          .strokeLineCap(LineCapStyle.Round)
          .strokeLineJoin(LineJoinStyle.Round)
          .antiAlias(true)
      }, (commands: string, index: number) => `stroke:${this.name}:${this.glyphSize}:${index}:${commands}:${String(this.color)}`)

      ForEach(this.definition().fillPaths, (commands: string, index: number) => {
        Path()
          .width(this.glyphSize)
          .height(this.glyphSize)
          .commands(this.scaledPath(commands))
          .fill(this.color)
          .stroke(Color.Transparent)
          .strokeWidth(0)
          .antiAlias(true)
      }, (commands: string, index: number) => `fill:${this.name}:${this.glyphSize}:${index}:${commands}:${String(this.color)}`)
    }
    .width(this.glyphSize)
    .height(this.glyphSize)
    .hitTestBehavior(HitTestMode.None)
    .accessibilityLevel('no')
  }
}
