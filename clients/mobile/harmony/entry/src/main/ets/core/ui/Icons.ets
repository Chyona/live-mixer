import { Theme } from './Theme';

@Component
export struct LmIcon {
  @Prop @Watch('onVisualChange') name: string = 'home';
  @Prop @Watch('onVisualChange') pixelSize: number = 20;
  @Prop @Watch('onVisualChange') color: string = Theme.ink2;
  @Prop @Watch('onVisualChange') strokeWidth: number = 1.8;

  private settings: RenderingContextSettings = new RenderingContextSettings(true);
  private ctx: CanvasRenderingContext2D = new CanvasRenderingContext2D(this.settings);
  private ready: boolean = false;

  onVisualChange(): void {
    if (this.ready) {
      this.draw();
    }
  }

  private draw(): void {
    const c: CanvasRenderingContext2D = this.ctx;
    const scale: number = this.pixelSize / 24;
    c.clearRect(0, 0, this.pixelSize, this.pixelSize);
    c.save();
    c.scale(scale, scale);
    c.strokeStyle = this.color;
    c.fillStyle = this.color;
    c.lineWidth = this.strokeWidth;
    c.lineCap = 'round';
    c.lineJoin = 'round';

    const name: string = this.name;
    if (name === 'home') {
      c.beginPath();
      c.moveTo(3.5, 10.5);
      c.lineTo(12, 3.5);
      c.lineTo(20.5, 10.5);
      c.stroke();
      c.beginPath();
      c.moveTo(5.5, 9.5);
      c.lineTo(5.5, 20);
      c.quadraticCurveTo(5.5, 21, 6.5, 21);
      c.lineTo(17.5, 21);
      c.quadraticCurveTo(18.5, 21, 18.5, 20);
      c.lineTo(18.5, 9.5);
      c.stroke();
      c.beginPath();
      c.moveTo(9.5, 21);
      c.lineTo(9.5, 15);
      c.lineTo(14.5, 15);
      c.lineTo(14.5, 21);
      c.stroke();
    } else if (name === 'works') {
      this.roundRect(3, 5, 18, 15, 3);
      c.stroke();
      this.fillPolygon([10, 9.5, 15, 12.5, 10, 15.5]);
    } else if (name === 'tasks') {
      c.beginPath();
      c.moveTo(9, 6);
      c.lineTo(20, 6);
      c.moveTo(9, 12);
      c.lineTo(20, 12);
      c.moveTo(9, 18);
      c.lineTo(20, 18);
      c.stroke();
      this.fillCircle(4.5, 6, 1);
      this.fillCircle(4.5, 12, 1);
      this.fillCircle(4.5, 18, 1);
    } else if (name === 'user') {
      c.beginPath();
      c.arc(12, 8, 4, 0, Math.PI * 2);
      c.stroke();
      c.beginPath();
      c.moveTo(4.5, 21);
      c.bezierCurveTo(4.5, 17, 7.9, 14.5, 12, 14.5);
      c.bezierCurveTo(16.1, 14.5, 19.5, 17, 19.5, 21);
      c.stroke();
    } else if (name === 'chevronLeft') {
      this.polyline([15, 5, 8, 12, 15, 19]);
    } else if (name === 'chevronRight') {
      this.polyline([9, 5, 16, 12, 9, 19]);
    } else if (name === 'plus') {
      c.beginPath();
      c.moveTo(12, 5);
      c.lineTo(12, 19);
      c.moveTo(5, 12);
      c.lineTo(19, 12);
      c.stroke();
    } else if (name === 'minus') {
      c.beginPath();
      c.moveTo(5, 12);
      c.lineTo(19, 12);
      c.stroke();
    } else if (name === 'close') {
      c.beginPath();
      c.moveTo(6, 6);
      c.lineTo(18, 18);
      c.moveTo(18, 6);
      c.lineTo(6, 18);
      c.stroke();
    } else if (name === 'play') {
      this.fillPolygon([7.5, 4.8, 19.5, 12, 7.5, 19.2]);
    } else if (name === 'pause') {
      this.fillRoundRect(6.5, 5, 4, 14, 1.2);
      this.fillRoundRect(13.5, 5, 4, 14, 1.2);
    } else if (name === 'copy') {
      this.roundRect(9, 9, 11, 11, 2.5);
      c.stroke();
      c.beginPath();
      c.moveTo(5, 15);
      c.lineTo(5, 6);
      c.quadraticCurveTo(5, 4, 7, 4);
      c.lineTo(16, 4);
      c.stroke();
    } else if (name === 'check') {
      this.polyline([4.5, 12.5, 9.5, 17.5, 19.5, 6.5]);
    } else if (name === 'sparkle') {
      this.fillPolygon([12, 2.5, 14.4, 9.6, 21.5, 12, 14.4, 14.4, 12, 21.5, 9.6, 14.4, 2.5, 12, 9.6, 9.6]);
    } else if (name === 'upload') {
      c.beginPath();
      c.moveTo(12, 16);
      c.lineTo(12, 4);
      c.moveTo(7, 9);
      c.lineTo(12, 4);
      c.lineTo(17, 9);
      c.stroke();
      c.beginPath();
      c.moveTo(4, 17);
      c.lineTo(4, 19);
      c.quadraticCurveTo(4, 21, 6, 21);
      c.lineTo(18, 21);
      c.quadraticCurveTo(20, 21, 20, 19);
      c.lineTo(20, 17);
      c.stroke();
    } else if (name === 'image') {
      this.roundRect(3, 4, 18, 16, 3);
      c.stroke();
      this.strokeCircle(8.5, 9.5, 1.5);
      c.beginPath();
      c.moveTo(21, 15);
      c.lineTo(16, 10);
      c.lineTo(5, 20);
      c.stroke();
    } else if (name === 'mic') {
      this.roundRect(9, 3, 6, 11, 3);
      c.stroke();
      c.beginPath();
      c.moveTo(5, 11);
      c.bezierCurveTo(5, 22, 19, 22, 19, 11);
      c.moveTo(12, 18);
      c.lineTo(12, 21);
      c.moveTo(9, 21);
      c.lineTo(15, 21);
      c.stroke();
    } else if (name === 'face') {
      this.polyline([4, 8, 4, 6, 6, 4, 8, 4]);
      this.polyline([16, 4, 18, 4, 20, 6, 20, 8]);
      this.polyline([20, 16, 20, 18, 18, 20, 16, 20]);
      this.polyline([8, 20, 6, 20, 4, 18, 4, 16]);
      this.fillCircle(9, 10, 1);
      this.fillCircle(15, 10, 1);
      c.beginPath();
      c.moveTo(9, 15);
      c.quadraticCurveTo(12, 17.5, 15, 15);
      c.stroke();
    } else if (name === 'scissors') {
      c.beginPath();
      c.moveTo(4, 5);
      c.lineTo(19.5, 18.5);
      c.moveTo(20, 5);
      c.lineTo(4.5, 18.5);
      c.stroke();
      this.strokeCircle(6, 18.5, 2.2);
      this.strokeCircle(18, 18.5, 2.2);
    } else if (name === 'clock') {
      this.strokeCircle(12, 12, 9);
      this.polyline([12, 7, 12, 12, 15.2, 14]);
    } else if (name === 'alert') {
      this.polyline([12, 3.2, 2.8, 20, 21.2, 20, 12, 3.2]);
      c.beginPath();
      c.moveTo(12, 9);
      c.lineTo(12, 14);
      c.moveTo(12, 17.2);
      c.lineTo(12, 17.5);
      c.stroke();
    } else if (name === 'music') {
      c.beginPath();
      c.moveTo(9, 18);
      c.lineTo(9, 5);
      c.lineTo(20, 3);
      c.lineTo(20, 16);
      c.stroke();
      this.strokeCircle(6, 18, 3);
      this.strokeCircle(17, 16, 3);
    } else if (name === 'volume') {
      c.beginPath();
      c.moveTo(4, 9.5);
      c.lineTo(7.5, 9.5);
      c.lineTo(12.5, 5.5);
      c.lineTo(12.5, 18.5);
      c.lineTo(7.5, 14.5);
      c.lineTo(4, 14.5);
      c.closePath();
      c.stroke();
      c.beginPath();
      c.moveTo(16, 9);
      c.quadraticCurveTo(18.2, 12, 16, 15);
      c.moveTo(18.5, 6.5);
      c.quadraticCurveTo(22.3, 12, 18.5, 17.5);
      c.stroke();
    } else if (name === 'download') {
      c.beginPath();
      c.moveTo(12, 4);
      c.lineTo(12, 16);
      c.moveTo(7, 11);
      c.lineTo(12, 16);
      c.lineTo(17, 11);
      c.moveTo(4, 19.5);
      c.lineTo(20, 19.5);
      c.stroke();
    } else if (name === 'share') {
      c.beginPath();
      c.moveTo(12, 15);
      c.lineTo(12, 4);
      c.moveTo(8, 8);
      c.lineTo(12, 4);
      c.lineTo(16, 8);
      c.stroke();
      c.beginPath();
      c.moveTo(5, 12);
      c.lineTo(5, 18);
      c.quadraticCurveTo(5, 20, 7, 20);
      c.lineTo(17, 20);
      c.quadraticCurveTo(19, 20, 19, 18);
      c.lineTo(19, 12);
      c.stroke();
    } else if (name === 'folder') {
      c.beginPath();
      c.moveTo(3, 7);
      c.quadraticCurveTo(3, 5, 5, 5);
      c.lineTo(9, 5);
      c.lineTo(11, 7);
      c.lineTo(19, 7);
      c.quadraticCurveTo(21, 7, 21, 9);
      c.lineTo(21, 17);
      c.quadraticCurveTo(21, 19, 19, 19);
      c.lineTo(5, 19);
      c.quadraticCurveTo(3, 19, 3, 17);
      c.closePath();
      c.stroke();
    } else if (name === 'bell') {
      c.beginPath();
      c.moveTo(6, 9.5);
      c.bezierCurveTo(6, -1, 18, -1, 18, 9.5);
      c.bezierCurveTo(18, 14.5, 20, 15.5, 20, 15.5);
      c.lineTo(4, 15.5);
      c.bezierCurveTo(4, 15.5, 6, 14.5, 6, 9.5);
      c.moveTo(10, 19);
      c.quadraticCurveTo(12, 21, 14, 19);
      c.stroke();
    } else if (name === 'search') {
      this.strokeCircle(11, 11, 6.5);
      c.beginPath();
      c.moveTo(16, 16);
      c.lineTo(20.5, 20.5);
      c.stroke();
    } else if (name === 'trash') {
      c.beginPath();
      c.moveTo(4, 7);
      c.lineTo(20, 7);
      c.moveTo(9, 7);
      c.lineTo(9, 4);
      c.lineTo(15, 4);
      c.lineTo(15, 7);
      c.moveTo(6.5, 7);
      c.lineTo(7.5, 20);
      c.lineTo(16.5, 20);
      c.lineTo(17.5, 7);
      c.moveTo(10, 11);
      c.lineTo(10, 16);
      c.moveTo(14, 11);
      c.lineTo(14, 16);
      c.stroke();
    } else if (name === 'settings') {
      this.strokeCircle(12, 12, 3);
      this.polyline([12, 2.8, 12, 5.6]);
      this.polyline([12, 18.4, 12, 21.2]);
      this.polyline([4.5, 6, 6.5, 8]);
      this.polyline([17.5, 16, 19.5, 18]);
      this.polyline([2.8, 12, 5.6, 12]);
      this.polyline([18.4, 12, 21.2, 12]);
      this.polyline([4.5, 18, 6.5, 16]);
      this.polyline([17.5, 8, 19.5, 6]);
    } else if (name === 'cloud') {
      c.beginPath();
      c.moveTo(7, 18.5);
      c.bezierCurveTo(1, 18.5, 1, 10, 6.4, 9.5);
      c.bezierCurveTo(8, 4.5, 15, 4, 18, 9.8);
      c.bezierCurveTo(23.5, 9.8, 23.5, 18.5, 17.6, 18.5);
      c.closePath();
      c.stroke();
    } else if (name === 'refresh') {
      c.beginPath();
      c.moveTo(20, 11);
      c.bezierCurveTo(18, 2, 5, 2, 5.1, 8);
      c.moveTo(4, 4);
      c.lineTo(4, 8);
      c.lineTo(8, 8);
      c.moveTo(4, 13);
      c.bezierCurveTo(6, 22, 19, 22, 18.9, 16);
      c.moveTo(20, 20);
      c.lineTo(20, 16);
      c.lineTo(16, 16);
      c.stroke();
    } else if (name === 'more') {
      this.fillCircle(5, 12, 1.4);
      this.fillCircle(12, 12, 1.4);
      this.fillCircle(19, 12, 1.4);
    } else if (name === 'captions') {
      this.roundRect(3, 5, 18, 14, 3);
      c.stroke();
      c.beginPath();
      c.moveTo(7, 12);
      c.lineTo(11, 12);
      c.moveTo(13, 12);
      c.lineTo(17, 12);
      c.moveTo(7, 15.5);
      c.lineTo(14, 15.5);
      c.stroke();
    } else if (name === 'lock') {
      this.roundRect(5, 10.5, 14, 10, 2.5);
      c.stroke();
      c.beginPath();
      c.moveTo(8, 10.5);
      c.lineTo(8, 8);
      c.bezierCurveTo(8, 3, 16, 3, 16, 8);
      c.lineTo(16, 10.5);
      c.stroke();
    } else if (name === 'film') {
      this.roundRect(3, 4, 18, 16, 3);
      c.stroke();
      c.beginPath();
      c.moveTo(8, 4);
      c.lineTo(8, 20);
      c.moveTo(16, 4);
      c.lineTo(16, 20);
      c.moveTo(3, 9.5);
      c.lineTo(8, 9.5);
      c.moveTo(3, 14.5);
      c.lineTo(8, 14.5);
      c.moveTo(16, 9.5);
      c.lineTo(21, 9.5);
      c.moveTo(16, 14.5);
      c.lineTo(21, 14.5);
      c.stroke();
    } else if (name === 'bolt') {
      this.fillPolygon([13, 2.5, 5, 13.5, 10.5, 13.5, 10, 21.5, 18, 10.5, 12.5, 10.5]);
    } else if (name === 'monitor') {
      this.roundRect(3, 4, 18, 12, 2.5);
      c.stroke();
      c.beginPath();
      c.moveTo(8, 20);
      c.lineTo(16, 20);
      c.moveTo(12, 16);
      c.lineTo(12, 20);
      c.stroke();
    } else if (name === 'link') {
      c.beginPath();
      c.moveTo(10, 14);
      c.bezierCurveTo(14, 18, 17, 14, 18.7, 11);
      c.bezierCurveTo(23, 4, 14, -1, 10, 5.3);
      c.lineTo(8.5, 6.8);
      c.moveTo(14, 10);
      c.bezierCurveTo(10, 6, 7, 10, 5.3, 13);
      c.bezierCurveTo(1, 20, 10, 25, 14, 18.7);
      c.lineTo(15.5, 17.2);
      c.stroke();
    } else if (name === 'video') {
      this.roundRect(3, 6, 12, 12, 3);
      c.stroke();
      c.beginPath();
      c.moveTo(15, 10.5);
      c.lineTo(21, 7);
      c.lineTo(21, 17);
      c.lineTo(15, 13.5);
      c.stroke();
    } else {
      this.strokeCircle(12, 12, 8);
    }
    c.restore();
  }

  private roundRect(x: number, y: number, w: number, h: number, r: number): void {
    const c: CanvasRenderingContext2D = this.ctx;
    c.beginPath();
    c.moveTo(x + r, y);
    c.lineTo(x + w - r, y);
    c.quadraticCurveTo(x + w, y, x + w, y + r);
    c.lineTo(x + w, y + h - r);
    c.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
    c.lineTo(x + r, y + h);
    c.quadraticCurveTo(x, y + h, x, y + h - r);
    c.lineTo(x, y + r);
    c.quadraticCurveTo(x, y, x + r, y);
    c.closePath();
  }

  private fillRoundRect(x: number, y: number, w: number, h: number, r: number): void {
    this.roundRect(x, y, w, h, r);
    this.ctx.fill();
  }

  private strokeCircle(x: number, y: number, r: number): void {
    const c: CanvasRenderingContext2D = this.ctx;
    c.beginPath();
    c.arc(x, y, r, 0, Math.PI * 2);
    c.stroke();
  }

  private fillCircle(x: number, y: number, r: number): void {
    const c: CanvasRenderingContext2D = this.ctx;
    c.beginPath();
    c.arc(x, y, r, 0, Math.PI * 2);
    c.fill();
  }

  private polyline(points: number[]): void {
    const c: CanvasRenderingContext2D = this.ctx;
    c.beginPath();
    for (let i: number = 0; i < points.length; i += 2) {
      if (i === 0) {
        c.moveTo(points[i], points[i + 1]);
      } else {
        c.lineTo(points[i], points[i + 1]);
      }
    }
    c.stroke();
  }

  private fillPolygon(points: number[]): void {
    const c: CanvasRenderingContext2D = this.ctx;
    c.beginPath();
    for (let i: number = 0; i < points.length; i += 2) {
      if (i === 0) {
        c.moveTo(points[i], points[i + 1]);
      } else {
        c.lineTo(points[i], points[i + 1]);
      }
    }
    c.closePath();
    c.fill();
  }

  build() {
    Canvas(this.ctx)
      .width(this.pixelSize)
      .height(this.pixelSize)
      .hitTestBehavior(HitTestMode.None)
      .onReady(() => {
        this.ready = true;
        this.draw();
      })
  }
}
