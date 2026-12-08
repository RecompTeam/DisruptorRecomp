#define FACTORY_SMOKE_BASE_HEIGHT 1788
#define FACTORY_SMOKE_RISE 1460
#define FACTORY_SMOKE_RISE_VARIATION 72
#define FACTORY_SMOKE_SECTIONS 16
#define FACTORY_SMOKE_GLSL_TEXT(value) FACTORY_SMOKE_GLSL_LITERAL(value)
#define FACTORY_SMOKE_GLSL_LITERAL(value) #value

static GLuint factory_smoke_program(void) {
    return build_program(
        "#version 330 core\n"
        "uniform vec4 camera, project, smoke, view_lens;\n"
        "uniform int supplied_mesh; layout(location=0) in vec3 mesh_position; layout(location=1) in vec2 mesh_plume; layout(location=2) in float mesh_seed;\n"
        PSX_CAMERA_SPACE_GLSL
        "out vec2 plume; out float depth; flat out float seed;\n"
        "const int corner[6] = int[6](0,1,2,2,1,3);\n"
        "const int sections = " FACTORY_SMOKE_GLSL_TEXT(FACTORY_SMOKE_SECTIONS) ";\n"
        "void main(){\n"
        "  if(supplied_mesh!=0){plume=mesh_plume;seed=mesh_seed;depth=mesh_position.z;vec3 p=camera_space(mesh_position,view_lens);"
        "gl_Position=vec4(p.x*project.x,p.z*project.y+p.y*project.z,p.z-2.0,p.z);return;}\n"
        "  int pipe = gl_VertexID / (sections * 6), strip = gl_VertexID % (sections * 6) / 6;\n"
        "  int vertex = corner[gl_VertexID % 6];\n"
        "  float section = float(strip + vertex / 2) / float(sections);\n"
        "  float height = section * section;\n"
        "  float side = (vertex & 1) == 0 ? -1.0 : 1.0;\n"
        "  seed = float(pipe);\n"
        "  plume = vec2(side, height);\n"
        "  vec2 forward = vec2(cos(camera.w), sin(camera.w));\n"
        "  vec2 right = vec2(forward.y, -forward.x);\n"
        "  float taper = (1.0 - height) * (1.0 - height);\n"
        "  float spread = 48.0 + 234.0 * (1.0 - taper * taper * (1.0 - height)) + 36.0 * height;\n"
        "  float meander = 54.0 * sin(8.5 * height + seed * 1.8 - smoke.x * 12.5663706) * height;\n"
        "  vec2 mouth = vec2(12448.0 + 256.0 * seed, 3136.0);\n"
        "  vec2 offset = mouth - camera.xz + vec2(340.0, 128.0) * height * height;\n"
        "  offset += right * (side * spread + meander);\n"
        "  float rise = " FACTORY_SMOKE_GLSL_TEXT(FACTORY_SMOKE_BASE_HEIGHT)
        ".0 + (" FACTORY_SMOKE_GLSL_TEXT(FACTORY_SMOKE_RISE)
        ".0 + " FACTORY_SMOKE_GLSL_TEXT(FACTORY_SMOKE_RISE_VARIATION)
        ".0 * sin(seed * 1.5)) * height - camera.y;\n"
        "  depth = dot(offset, forward);\n"
        "  vec3 p=camera_space(vec3(dot(offset,right),-rise,depth),view_lens);\n"
        "  gl_Position = vec4(p.x*project.x,p.z*project.y+p.y*project.z,p.z-2.0,p.z);\n"
        "}\n",
        "#version 330 core\n"
        "uniform vec4 smoke;\n"
        "in vec2 plume; in float depth; flat in float seed; out vec4 frag;\n"
        "const float grain_period = 32.0;\n"
        "float grain(vec2 position){\n"
        "  position.y = mod(position.y, grain_period);\n"
        "  vec3 hash = fract(position.xyx * 0.1031);\n"
        "  hash += dot(hash, hash.yzx + 33.33);\n"
        "  return fract((hash.x + hash.y) * hash.z);\n"
        "}\n"
        "float turbulence(vec2 position){\n"
        "  vec2 point = floor(position), part = fract(position);\n"
        "  part = part * part * (3.0 - 2.0 * part);\n"
        "  float low = mix(grain(point), grain(point + vec2(1.0, 0.0)), part.x);\n"
        "  float high = mix(grain(point + vec2(0.0, 1.0)), grain(point + vec2(1.0)), part.x);\n"
        "  return mix(low, high, part.y);\n"
        "}\n"
        "void main(){\n"
        "  float flow = plume.y * 13.0 - smoke.x * (2.0 * grain_period);\n"
        "  float billow = turbulence(vec2(0.35 + seed * 9.4, flow));\n"
        "  float across = plume.x - (billow - 0.5) * 0.22;\n"
        "  float detail = turbulence(vec2(across * 3.1 + seed * 13.7, flow * 2.0 + 4.3));\n"
        "  float radius = mix(0.61, 0.79, billow);\n"
        "  float edge = max(0.0, abs(across) + (0.53 - detail) * 0.14) / radius;\n"
        "  float thickness = sqrt(max(0.0, 1.0 - edge * edge));\n"
        "  float cover = thickness * (1.0 - smoothstep(0.79, 1.0, edge));\n"
        "  float falloff = smoothstep(0.0, 0.012, plume.y) * (1.0 - smoothstep(0.48, 1.0, plume.y));\n"
        "  float haze = smoke.z > smoke.y ? smoothstep(smoke.y, smoke.z, depth) : 0.0;\n"
        "  float pressure = smoothstep(0.14, 0.88, 0.72 * billow + 0.28 * detail);\n"
        "  float density = cover * falloff * (0.68 + 0.30 * pressure) * (1.0 - haze);\n"
        "  frag = vec4(0.105, 0.096, 0.083, density);\n"
        "}\n");
}

static int factory_smoke_mesh(CameraBatchBuffer *buffer,const float eye[3],float yaw,float phase,
                              PsxCameraProjection lens,double half_x,double half_y) {
    const int corner[6]={0,1,2,2,1,3};
    const float forward_x=cosf(yaw),forward_z=sinf(yaw),right_x=forward_z,right_z=-forward_x;
    int count=0;
    for(int pipe=0;pipe<3;++pipe)for(int strip=0;strip<FACTORY_SMOKE_SECTIONS;++strip)for(int face=0;face<2;++face){
        float triangle[3*6];PsxCameraRay points[3];
        for(int i=0;i<3;++i){
            const int vertex=corner[face*3+i];
            const float section=(float)(strip+vertex/2)/FACTORY_SMOKE_SECTIONS,height=section*section;
            const float side=(vertex&1)?1.0f:-1.0f,taper=(1.0f-height)*(1.0f-height);
            const float spread=48.0f+234.0f*(1.0f-taper*taper*(1.0f-height))+36.0f*height;
            const float meander=54.0f*sinf(8.5f*height+pipe*1.8f-phase*12.5663706f)*height;
            const float ox=12448.0f+256.0f*pipe-eye[0]+340.0f*height*height+right_x*(side*spread+meander);
            const float oz=3136.0f-eye[2]+128.0f*height*height+right_z*(side*spread+meander);
            const float rise=FACTORY_SMOKE_BASE_HEIGHT+(FACTORY_SMOKE_RISE+FACTORY_SMOKE_RISE_VARIATION*sinf(pipe*1.5f))*height-eye[1];
            points[i]=(PsxCameraRay){ox*right_x+oz*right_z,-rise,ox*forward_x+oz*forward_z};
            float *v=&triangle[i*6];v[0]=(float)points[i].x;v[1]=(float)points[i].y;v[2]=(float)points[i].z;
            v[3]=side;v[4]=height;v[5]=(float)pipe;
        }
        if(!camera_aux_triangle(buffer,&count,triangle,6,5,points,lens,half_x,half_y))return -1;
    }
    return count;
}

#undef FACTORY_SMOKE_GLSL_TEXT
#undef FACTORY_SMOKE_GLSL_LITERAL
