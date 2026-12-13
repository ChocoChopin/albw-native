/* ALBW's native H3D shader takes row-major c86..89 projection and
 * c90..92 affine view matrices and then converts PICA Z to OpenGL Z.
 * All public target matrices here are column-major, RAW framebuffer GL
 * clip (the LCD rotation is applied after rendering). No game state or
 * shader source is modified. */
#ifndef ALBW_DVR_PROJECTION_H
#define ALBW_DVR_PROJECTION_H
#include <math.h>
#include <stddef.h>
#include <string.h>
static inline int dvr_finite_floats(const float *p, size_t n) {
    if (!p) return 0;
    for (size_t i=0;i<n;++i) if (!isfinite(p[i])) return 0;
    return 1;
}
/* General affine inverse (not a rigid/orthonormal assumption). */
static inline int dvr_inverse_affine_rows(const float v[12], double inv[16]) {
    if (!dvr_finite_floats(v,12)) return 0;
    double a=v[0], b=v[1], c=v[2], d=v[4], e=v[5], f=v[6], g=v[8], h=v[9], i=v[10];
    double det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    double norm=fmax(fmax(fabs(a),fabs(b)),fabs(c));
    norm=fmax(norm,fmax(fmax(fabs(d),fabs(e)),fabs(f)));
    norm=fmax(norm,fmax(fmax(fabs(g),fabs(h)),fabs(i)));
    if (!isfinite(det)||norm==0||fabs(det)<=1e-12*norm*norm*norm) return 0;
    const double m[16]={
        (e*i-f*h)/det,(c*h-b*i)/det,(b*f-c*e)/det,0,
        (f*g-d*i)/det,(a*i-c*g)/det,(c*d-a*f)/det,0,
        (d*h-e*g)/det,(b*g-a*h)/det,(a*e-b*d)/det,0,
        0,0,0,1
    };
    memcpy(inv,m,sizeof m);
    for (unsigned r=0;r<3;++r) inv[4*r+3]=-(inv[4*r]*v[3]+inv[4*r+1]*v[7]+inv[4*r+2]*v[11]);
    return 1;
}
/* Choose P' such that pica_out(P' * V * world) == target * world.
 * Preserve the captured V used by normals, view vectors, etc. (Their
 * native lighting convention is unchanged; eye-dependent material/fog
 * behavior requires separate validation.) */
static inline int dvr_projection_for_target(const float v[12], const float target[16], float pica_rows[16]) {
    if (!pica_rows||!dvr_finite_floats(target,16)) return 0;
    double iv[16], r[16]={0};
    if (!dvr_inverse_affine_rows(v,iv)) return 0;
    for (unsigned row=0;row<4;++row) for (unsigned col=0;col<4;++col)
        for (unsigned k=0;k<4;++k) r[4*row+col]+=(double)target[4*k+row]*iv[4*k+col];
    /* Invert pica_out: z_pica=-(z_gl+w_gl)/2. */
    for (unsigned col=0;col<4;++col) r[8+col]=-.5*(r[8+col]+r[12+col]);
    float result[16];
    for (unsigned k=0;k<16;++k) { result[k]=(float)r[k]; if (!isfinite(result[k])) return 0; }
    memcpy(pica_rows,result,sizeof result);
    return 1;
}
/* Independent desktop probe: retain native projection; move the world
 * about a chosen anchor by pitch, then translate along the camera axis.
 * Eye offset is in the native view's X units. This is a diagnostic, not
 * the actual tracked headset projection. */
static inline int dvr_probe_target(const float view[12],const float proj[16],const float anchor[3],
                                   float pitch,float delta_z,float eye_x,float out[16]) {
    if (!out||!dvr_finite_floats(view,12)||!dvr_finite_floats(proj,16)||!dvr_finite_floats(anchor,3)
        ||!isfinite(pitch)||!isfinite(delta_z)||!isfinite(eye_x)) return 0;
    double s=sin(pitch), c=cos(pitch);
    double rot[16]={1,0,0,0, 0,c,-s,0, 0,s,c,0, 0,0,0,1};
    for (unsigned i=0;i<3;++i) rot[4*i+3]=anchor[i]-rot[4*i]*anchor[0]-rot[4*i+1]*anchor[1]-rot[4*i+2]*anchor[2];
    double v[16]={0}, w[16]={0};
    for (unsigned i=0;i<12;++i) v[i]=view[i];
    v[15]=1;
    for (unsigned i=0;i<4;++i) for (unsigned j=0;j<4;++j)
        for (unsigned k=0;k<4;++k) w[4*i+j]+=v[4*i+k]*rot[4*k+j];
    w[3]-=eye_x; w[11]+=delta_z;
    double p[16]={0};
    for (unsigned i=0;i<4;++i) for (unsigned j=0;j<4;++j)
        for (unsigned k=0;k<4;++k) p[4*i+j]+=proj[4*i+k]*w[4*k+j];
    float q[16];
    for (unsigned i=0;i<4;++i) for (unsigned j=0;j<4;++j)
        q[4*j+i]=(float)(i==2 ? -2*p[8+j]-p[12+j] : p[4*i+j]);
    if (!dvr_finite_floats(q,16)) return 0;
    memcpy(out,q,sizeof q); return 1;
}
#endif
