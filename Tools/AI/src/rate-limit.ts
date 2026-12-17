import { ControlFailure } from './errors.js';

export class RateBudget {
  private tokens: number;
  private last: number;
  constructor(private readonly capacity: number, private readonly perSecond: number, private readonly now:()=>number = Date.now) { this.tokens=capacity; this.last=now(); }
  take(): void {
    const now=this.now(); this.tokens=Math.min(this.capacity,this.tokens+Math.max(0,now-this.last)*this.perSecond/1000); this.last=now;
    if (this.tokens<1) throw new ControlFailure('RateLimited','Local request rate exceeded.',true);
    this.tokens--;
  }
}
