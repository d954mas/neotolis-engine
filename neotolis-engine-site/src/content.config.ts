import { defineCollection, z } from 'astro:content';
import { glob } from 'astro/loaders';

const examples = defineCollection({
  loader: glob({
    pattern: '*/site_promo/index.md',
    base: '../examples',
    generateId: ({ entry }) => entry.split('/')[0],
  }),
  schema: z.object({
    title: z.string(),
    description: z.string(),
    controls: z.string().optional(), // only when the example does not show them itself
  }),
});

export const collections = { examples };
