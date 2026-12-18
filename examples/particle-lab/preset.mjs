export const defaults = Object.freeze({
  version:1, rain:false, seed:193, rate:164, lift:6.8, spread:2.4, gravity:9.8, wind:1.6,
  bounce:.54, contact:true, children:2, trail:.24, color:"#ff813e", start:1.45, mid:.85, end:.12
});

export const shower = Object.freeze({...defaults,rain:true,rate:300,lift:6,spread:.2,wind:-4,
  bounce:.08,trail:.08,color:"#68bdff",start:.42,mid:.7,end:.05});

// Lower limit, upper limit, step, unit.
export const ranges = {
  rate:[0,320,1,"/s"], lift:[1,9,.1,"m/s"], spread:[0,5,.1,"m/s"], gravity:[1,18,.1,"m/s²"],
  wind:[-9,9,.1,"m/s"], bounce:[0,1,.01,""], children:[0,5,1,""], trail:[0,.6,.01,"s"],
  start:[0,2,.01,"×"], mid:[0,2,.01,"×"], end:[0,2,.01,"×"], seed:[1,999999,1,""]
};

export function validate(data) {
  if (!data || data.version !== 1 || typeof data.rain !== "boolean" || typeof data.contact !== "boolean" ||
      typeof data.color !== "string" || !/^#[0-9a-f]{6}$/i.test(data.color) ||
      Object.keys(data).some(key => !Object.hasOwn(defaults,key)))
    throw Error("Choose a Particle Lab v1 JSON file.");
  for (const [k,[min,max,step]] of Object.entries(ranges)) {
    const n=data[k];
    if (!Number.isFinite(n) || n < min || n > max || Math.abs(n/step-Math.round(n/step))>1e-6)
      throw Error("Check "+k+" ("+min+" to "+max+", step "+step+").");
  }
  return {...data};
}

export function rgb(color) {
  return color.slice(1).match(/../g).map(s => (parseInt(s,16)/255)**2.2);
}
