# ui

A pure-VSS Native UI and Styling Engine for building responsive websites, landing pages, and web applications without writing raw HTML or CSS.

## Quick Start

```vss
grab ui

note Create a responsive page with modern dark theme
make my_site becomes ui.page("My Next-Gen VSS Website", "dark")

note Add a navigation bar
make nav becomes ui.navbar("VSS Platform", "https://vss-lang.org")
nav.add_link("Docs", "/docs")
nav.add_link("Showcase", "/showcase")
nav.add_link("GitHub", "https://github.com/siddharth-1118/vss-language")
my_site.attach(nav)

note Add an announcement banner
make banner becomes ui.container()
banner.attach(ui.alert("Welcome to VSS v2.1! Native UI generation is now active.", "success"))
my_site.attach(banner)

note Add a Hero section
make hero_banner becomes ui.hero("Build Native Web & Apps in Pure VSS", "No HTML/CSS strings or node_modules needed. Everything is built natively with VSS objects and intuitive styles.", "Get Started", "/get-started")
my_site.attach(hero_banner)

note Add responsive 3-column feature grid
make features becomes ui.container()
make grid becomes ui.grid()
grid.attach(ui.card("Zero Boilerplate", "Build full-stack responsive web applications using clean VSS tasks.", "Speed"))
grid.attach(ui.card("Native Style Engine", "Pre-styled with dark/light themes, typography, and glassmorphism without touching CSS.", "Design"))
grid.attach(ui.card("Universal Language", "The same code works for server APIs, browser desktop rendering, and website UI.", "Full-Stack"))
features.attach(grid)
my_site.attach(features)

note Add a newsletter subscription form
make subscribe_box becomes ui.container()
subscribe_box.style("max-width", "500px")
subscribe_box.attach(ui.heading("Subscribe to Updates", 3))

make sub_form becomes ui.form("/api/subscribe", "POST")
sub_form.attach(ui.input("email", "Enter your email address...", "email"))
sub_form.attach(ui.button("Subscribe Now", "#", "primary"))
subscribe_box.attach(sub_form)
my_site.attach(subscribe_box)

note Add footer
my_site.attach(ui.footer("Copyright (c) 2026 Vooka Sai Siddharth • Pure VSS Language"))

note Save the complete site to an HTML file
my_site.save("public/index.html")
```

## Features

### 1. Built-in Design System
- **Automatic Themes**: Choose `"dark"` or `"light"`. The UI engine automatically generates harmonic background, border, text, card, and button color palettes.
- **Responsive Layouts**: `.container()` provides standard 1200px responsive max-width, while `.grid()` adapts automatically across mobile, tablet, and desktop screens.
- **Glassmorphic Cards**: `.card(title, desc, badge)` includes rounded borders, subtle drop-shadows, and category badges.

### 2. Available Components
- `ui.page(title, theme)`: Top-level page container with embedded design system.
- `ui.navbar(brand, url)`: Navigation header; call `.add_link(label, url)` to add items.
- `ui.hero(title, subtitle, cta_text, cta_url)`: Eye-catching header banner with call-to-action button.
- `ui.grid()`: Auto-fitting responsive grid layout.
- `ui.card(title, description, badge)`: Modern showcase card.
- `ui.button(label, url, variant)`: Buttons with `"primary"`, `"secondary"`, or `"accent"` themes.
- `ui.alert(message, variant)`: Callout box with `"info"`, `"success"`, or `"warning"`.
- `ui.heading(text, level)`: Responsive headings (`1` through `4`).
- `ui.paragraph(text)`: Styled body text with proper line heights.
- `ui.input(name, placeholder, type)`: Pre-styled text, email, and password input fields.
- `ui.form(action, method)`: Form wrapper for server submission.
- `ui.image(src, alt)`: Responsive image with rounded corners.
- `ui.footer(copyright_text)`: Standard footer section.

### 3. Custom Elements & Styling
You can create any custom HTML element and apply CSS inline or by class:
```vss
make box becomes ui.element("div")
box.add_class("custom-card")
box.style("background", "#1e293b")
box.style("padding", "20px")
box.text("Hello custom UI!")
```
