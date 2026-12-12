<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">
  <title>Omamp</title>
  <desc>A dark hardware dot-matrix audio display with glowing circular LED spectrum columns and bright peak dots, in the theme's colors, with a hard shadow.</desc>
  <defs>
    <linearGradient id="omampAccent" x1="0" y1="1" x2="0" y2="0">
      <stop offset="0" stop-color="{{ mix accent background 22% }}"/>
      <stop offset="0.65" stop-color="{{ accent }}"/>
      <stop offset="1" stop-color="{{ mix accent foreground 40% }}"/>
    </linearGradient>
  </defs>
  <g transform="translate(256 256) scale(1.16) translate(-256 -256)">
    <!-- Hardware dot-matrix panel with Accent Paper hard shadow -->
    <rect x="76" y="76" width="360" height="360" rx="68" fill="{{ icon_shadow }}" transform="translate(0 10)"/>
    <rect x="76" y="76" width="360" height="360" rx="68" fill="{{ mix background accent 10% }}" stroke="{{ mix accent background 42% }}" stroke-width="5"/>

    <!-- Unlit recessed 7x7 LED matrix wells -->
    <g fill="{{ mix background foreground 14% }}">
      <!-- Row 0 (top) -->
      <circle cx="136" cy="136" r="14"/><circle cx="176" cy="136" r="14"/><circle cx="216" cy="136" r="14"/><circle cx="256" cy="136" r="14"/><circle cx="296" cy="136" r="14"/><circle cx="336" cy="136" r="14"/><circle cx="376" cy="136" r="14"/>
      <!-- Row 1 -->
      <circle cx="136" cy="176" r="14"/><circle cx="176" cy="176" r="14"/><circle cx="216" cy="176" r="14"/><circle cx="256" cy="176" r="14"/><circle cx="296" cy="176" r="14"/><circle cx="336" cy="176" r="14"/><circle cx="376" cy="176" r="14"/>
      <!-- Row 2 -->
      <circle cx="136" cy="216" r="14"/><circle cx="176" cy="216" r="14"/><circle cx="216" cy="216" r="14"/><circle cx="256" cy="216" r="14"/><circle cx="296" cy="216" r="14"/><circle cx="336" cy="216" r="14"/><circle cx="376" cy="216" r="14"/>
      <!-- Row 3 -->
      <circle cx="136" cy="256" r="14"/><circle cx="176" cy="256" r="14"/><circle cx="216" cy="256" r="14"/><circle cx="256" cy="256" r="14"/><circle cx="296" cy="256" r="14"/><circle cx="336" cy="256" r="14"/><circle cx="376" cy="256" r="14"/>
      <!-- Row 4 -->
      <circle cx="136" cy="296" r="14"/><circle cx="176" cy="296" r="14"/><circle cx="216" cy="296" r="14"/><circle cx="256" cy="296" r="14"/><circle cx="296" cy="296" r="14"/><circle cx="336" cy="296" r="14"/><circle cx="376" cy="296" r="14"/>
      <!-- Row 5 -->
      <circle cx="136" cy="336" r="14"/><circle cx="176" cy="336" r="14"/><circle cx="216" cy="336" r="14"/><circle cx="256" cy="336" r="14"/><circle cx="296" cy="336" r="14"/><circle cx="336" cy="336" r="14"/><circle cx="376" cy="336" r="14"/>
      <!-- Row 6 (bottom) -->
      <circle cx="136" cy="376" r="14"/><circle cx="176" cy="376" r="14"/><circle cx="216" cy="376" r="14"/><circle cx="256" cy="376" r="14"/><circle cx="296" cy="376" r="14"/><circle cx="336" cy="376" r="14"/><circle cx="376" cy="376" r="14"/>
    </g>

    <!-- Lit LED spectrum columns (heights: 2, 4, 6, 5, 7, 4, 3) -->
    <g fill="url(#omampAccent)">
      <!-- Col 0 (h=2) -->
      <circle cx="136" cy="376" r="15.5"/>
      <!-- Col 1 (h=4) -->
      <circle cx="176" cy="376" r="15.5"/><circle cx="176" cy="336" r="15.5"/><circle cx="176" cy="296" r="15.5"/>
      <!-- Col 2 (h=6) -->
      <circle cx="216" cy="376" r="15.5"/><circle cx="216" cy="336" r="15.5"/><circle cx="216" cy="296" r="15.5"/><circle cx="216" cy="256" r="15.5"/><circle cx="216" cy="216" r="15.5"/>
      <!-- Col 3 (h=5) -->
      <circle cx="256" cy="376" r="15.5"/><circle cx="256" cy="336" r="15.5"/><circle cx="256" cy="296" r="15.5"/><circle cx="256" cy="256" r="15.5"/>
      <!-- Col 4 (h=7) -->
      <circle cx="296" cy="376" r="15.5"/><circle cx="296" cy="336" r="15.5"/><circle cx="296" cy="296" r="15.5"/><circle cx="296" cy="256" r="15.5"/><circle cx="296" cy="216" r="15.5"/><circle cx="296" cy="176" r="15.5"/>
      <!-- Col 5 (h=4) -->
      <circle cx="336" cy="376" r="15.5"/><circle cx="336" cy="336" r="15.5"/><circle cx="336" cy="296" r="15.5"/>
      <!-- Col 6 (h=3) -->
      <circle cx="376" cy="376" r="15.5"/><circle cx="376" cy="336" r="15.5"/>
    </g>

    <!-- Incandescent floating peak-hold LED caps -->
    <g fill="{{ mix accent foreground 56% }}">
      <circle cx="136" cy="336" r="15.5"/>
      <circle cx="176" cy="256" r="15.5"/>
      <circle cx="216" cy="176" r="15.5"/>
      <circle cx="256" cy="216" r="15.5"/>
      <circle cx="296" cy="136" r="15.5"/>
      <circle cx="336" cy="256" r="15.5"/>
      <circle cx="376" cy="296" r="15.5"/>
    </g>
  </g>
</svg>
