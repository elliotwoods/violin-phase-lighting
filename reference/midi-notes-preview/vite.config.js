import { defineConfig } from 'vite';

export default defineConfig({
  server: {
    host: true, // expose on LAN so other machines can view the preview
    open: true,
  },
});
