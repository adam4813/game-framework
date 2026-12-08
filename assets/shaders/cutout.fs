in vec2 fragTexCoord;
in vec4 fragColor;

uniform sampler2D texture0;
uniform vec4 colDiffuse;

out vec4 finalColor;

// Alpha-tested cutout: texels whose own alpha is below one half are dropped (sprite gaps), the rest are tinted by the
// vertex color and the material color. The vertex alpha is plain opacity, so a Translucent cutout blends.
void main()
{
    vec4 texelColor = texture(texture0, fragTexCoord);
    // Test the texture's own alpha, so a see-through cutout keeps its silhouette.
    if (texelColor.a < 0.5)
        discard;
    finalColor = texelColor * fragColor * colDiffuse;
}
